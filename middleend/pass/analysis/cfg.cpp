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

        std::map<size_t, bool> visited;
        buildFromBlock(0, visited);

        // 从入口遍历后，只把访问到的基本块挂回函数，其余块连同内部指令一起释放。
        auto blocks_temp = func->blocks;
        func->blocks.clear();

        for (auto& [blockId, block] : blocks_temp)
        {
            if (visited[blockId]) func->blocks[blockId] = block;
            else
                delete block;
        }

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
        for (auto& [blockId, block] : id2block)
        {
            const auto& predecessors = invG_id[blockId];
            for (auto* inst : block->insts)
            {
                if (inst->opcode != Operator::PHI) break;
                auto& incoming = static_cast<PhiInst*>(inst)->incomingVals;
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
        const auto end = currentBlock->insts.end();
        auto term = std::find_if(currentBlock->insts.begin(), end, [](Instruction* inst) {
            return inst->isTerminator();
        });
        if (term == end) return;

        Instruction* terminator = *term;
        if (terminator->opcode == Operator::BR_COND)
        {
            auto* branch = static_cast<BrCondInst*>(terminator);
            if (branch->trueTar == branch->falseTar)
            {
                // 两个目标相同时合并成一条边，保持 Phi 的输入与前驱标号一一对应。
                terminator = new BrUncondInst(branch->trueTar);
                *term = terminator;
                delete branch;
            }
        }
        const auto trailing = std::next(term);
        for (auto it = trailing; it != end; ++it) delete *it;
        currentBlock->insts.erase(trailing, end);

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
        if (auto* cached = getCached<CFG>(func)) return cached;

        auto* cfg = new CFG();
        cfg->build(func);
        cache<CFG>(func, cfg);
        return cfg;
    }
}  // namespace ME::Analysis
