#include <middleend/pass/analysis/cfg.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/module/ir_function.h>
#include <middleend/module/ir_block.h>
#include <middleend/module/ir_instruction.h>
#include <middleend/module/ir_operand.h>
#include <algorithm>
#include <iterator>

namespace ME::Analysis
{
    CFG::CFG() { id2block.clear(); }

    void CFG::build(ME::Function& function)
    {
        func = &function;
        id2block.clear();

        for (auto& [blockId, block] : function.blocks) id2block[blockId] = block;

        if (id2block.empty()) return;

        // 删块不重排标签。即使只剩下 0、1、4 三个块，也要能用原来的编号访问 G_id[4]。
        size_t maxBlockId = 0;
        for (auto& [blockId, block] : id2block) maxBlockId = std::max(maxBlockId, blockId);

        G.clear();
        invG.clear();
        G_id.clear();
        invG_id.clear();

        G.resize(maxBlockId + 1);
        invG.resize(maxBlockId + 1);
        G_id.resize(maxBlockId + 1);
        invG_id.resize(maxBlockId + 1);

        // 只有从入口 0 沿跳转能到达的块才可能执行。两个孤立块即使互相跳转，也都应删去。
        std::map<size_t, bool> visited;
        buildFromBlock(0, visited);

        // 从入口遍历后，只把访问到的基本块挂回函数，其余块连同内部指令一起释放。
        // blocks_temp 只复制块指针。清空映射不会析构块，必须对每个不可达块恰好调用一次 delete。
        auto blocks_temp = func->blocks;
        func->blocks.clear();

        for (auto& [blockId, block] : blocks_temp)
        {
            if (visited[blockId]) func->blocks[blockId] = block;
            else
                delete block;
        }

        // 重新建立编号到存活块的映射，避免后续分析通过旧指针访问已释放的块。
        id2block.clear();
        for (auto& [blockId, block] : func->blocks) id2block[blockId] = block;

        for (size_t i = 0; i <= maxBlockId; ++i)
        {
            if (!visited[i]) continue;

            auto& edges = G_id[i];
            edges.erase(
                std::remove_if(edges.begin(), edges.end(), [&](size_t target_id) { return !visited[target_id]; }),
                edges.end());
        }

        for (size_t i = 0; i <= maxBlockId; ++i)
        {
            if (!visited[i]) continue;

            auto& edges = invG_id[i];
            edges.erase(
                std::remove_if(edges.begin(), edges.end(), [&](size_t source_id) { return !visited[source_id]; }),
                edges.end());
        }

        // 删块后按新的前驱表清理 Phi，避免留下已不存在的来源标号。
        // 例如 0、2 原来都跳向 1，删掉 2 后，块 1 里的 Phi 也要去掉 [值, %Block2]。
        // 即使来源块本身还活着，也只有仍然直接跳到当前块的来源才是有效前驱。
        for (auto& [blockId, block] : id2block)
        {
            const auto& predecessors = invG_id[blockId];
            for (auto* inst : block->insts)
            {
                // Phi 连续放在块首，遇到第一条普通指令就已检查完本块所有 Phi。
                if (inst->opcode != Operator::PHI) break;
                auto& incoming = static_cast<PhiInst*>(inst)->incomingVals;
                // incoming 的键是前驱标签。erase 返回下一个待查项，此时再自增就会漏查相邻的旧输入。
                for (auto it = incoming.begin(); it != incoming.end();)
                {
                    const size_t predecessor = static_cast<LabelOperand*>(it->first)->lnum;
                    if (std::find(predecessors.begin(), predecessors.end(), predecessor) == predecessors.end())
                        it = incoming.erase(it);
                    else
                        ++it;
                }
            }
        }
    }

    void CFG::buildFromBlock(size_t blockId, std::map<size_t, bool>& visited)
    {
        // 先标记再递归。遇到循环回边时仍记录这条边，但不再展开已访问的循环头。
        if (visited[blockId] || id2block.find(blockId) == id2block.end()) return;

        visited[blockId]        = true;
        ME::Block* currentBlock = id2block[blockId];

        // 仍以第一条终结指令确定后继。保留它的迭代器，便于删除块内余下的不可达指令。
        // Instruction* terminator = nullptr;
        // for (auto inst : currentBlock->insts)
        // {
        //     if (!inst->isTerminator()) continue;
        //
        //     terminator = inst;
        //     break;
        // }
        //
        // if (!terminator) return;
        // 例如一条 ret 后面又跟了一条 br。执行到 ret 就已返回，若按最后的 br 建边会误保留其目标块。
        const auto end = currentBlock->insts.end();
        auto term = std::find_if(currentBlock->insts.begin(), end, [](Instruction* inst) {
            return inst->isTerminator();
        });
        // 没有终结指令时缺少跳转依据，不能把编号紧随其后的块推断为后继。
        if (term == end) return;

        Instruction* terminator = *term;
        if (terminator->opcode == Operator::BR_COND)
        {
            auto* branch = static_cast<BrCondInst*>(terminator);
            if (branch->trueTar == branch->falseTar)
            {
                // 两个目标相同时合并成一条边，保持 Phi 的输入与前驱标号一一对应。
                // 条件取真或假都会去同一处。这里只替换分支，计算条件时可能发生的调用仍须执行。
                terminator = new BrUncondInst(branch->trueTar);
                *term = terminator;
                delete branch;
            }
        }
        // 保留终结指令本身。先释放后面不可达的指令对象，再从指针容器中移除对应区间。
        const auto trailing = std::next(term);
        for (auto it = trailing; it != end; ++it) delete *it;
        currentBlock->insts.erase(trailing, end);

        // 普通条件分支保留两个可能的出口，无条件分支只有一个出口，ret 没有后继。
        // 每条边同时登记正向和反向关系，支配分析从前者出发，Mem2Reg 可沿后者追查写入。
        if (terminator->opcode == Operator::BR_COND)
        {
            BrCondInst* brInst = static_cast<BrCondInst*>(terminator);

            if (brInst->trueTar->getType() == OperandType::LABEL && brInst->falseTar->getType() == OperandType::LABEL)
            {
                LabelOperand* trueLabel  = static_cast<LabelOperand*>(brInst->trueTar);
                LabelOperand* falseLabel = static_cast<LabelOperand*>(brInst->falseTar);

                size_t trueLabelId  = trueLabel->lnum;
                size_t falseLabelId = falseLabel->lnum;

                if (id2block.find(trueLabelId) != id2block.end())
                {
                    G[blockId].push_back(id2block[trueLabelId]);
                    G_id[blockId].push_back(trueLabelId);
                    invG[trueLabelId].push_back(currentBlock);
                    invG_id[trueLabelId].push_back(blockId);

                    buildFromBlock(trueLabelId, visited);
                }

                if (id2block.find(falseLabelId) != id2block.end())
                {
                    G[blockId].push_back(id2block[falseLabelId]);
                    G_id[blockId].push_back(falseLabelId);
                    invG[falseLabelId].push_back(currentBlock);
                    invG_id[falseLabelId].push_back(blockId);

                    buildFromBlock(falseLabelId, visited);
                }
            }
        }
        else if (terminator->opcode == Operator::BR_UNCOND)
        {
            BrUncondInst* brInst = static_cast<BrUncondInst*>(terminator);

            if (brInst->target->getType() == OperandType::LABEL)
            {
                LabelOperand* targetLabel   = static_cast<LabelOperand*>(brInst->target);
                size_t        targetLabelId = targetLabel->lnum;

                if (id2block.find(targetLabelId) != id2block.end())
                {
                    G[blockId].push_back(id2block[targetLabelId]);
                    G_id[blockId].push_back(targetLabelId);
                    invG[targetLabelId].push_back(currentBlock);
                    invG_id[targetLabelId].push_back(blockId);

                    buildFromBlock(targetLabelId, visited);
                }
            }
        }
    }

    template <>
    CFG* Manager::get<CFG>(Function& func)
    {
        // 命中缓存时不再执行上面的建图和清理。改变跳转目标后，调用方应先使旧分析失效。
        if (auto* cached = getCached<CFG>(func)) return cached;

        auto* cfg = new CFG();
        cfg->build(func);
        cache<CFG>(func, cfg);
        return cfg;
    }
}  // namespace ME::Analysis
