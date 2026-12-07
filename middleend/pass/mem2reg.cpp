#include <middleend/pass/mem2reg.h>
#include <middleend/pass/ir_uses.h>
#include <middleend/pass/analysis/dominfo.h>
#include <middleend/module/ir_function.h>
#include <map>

namespace ME
{
    namespace
    {
        struct BlockAccess
        {
            bool writes = false;
            bool readsBeforeWrite = false;
        };

        struct StackSlot
        {
            AllocaInst* alloca;
            std::map<size_t, BlockAccess> accesses;
        };

        // Lab3 读取局部标量时会生成零偏移 GEP。先把零偏移地址改写为原地址，以便识别直接访存。
        void foldIdentityGEPs(Function& function)
        {
            ValueReplacements replacements;
            InstructionSet removed;
            for (auto& [id, block] : function.blocks)
            {
                for (auto* inst : block->insts)
                {
                    if (inst->opcode != Operator::GETELEMENTPTR) continue;
                    auto* gep = static_cast<GEPInst*>(inst);
                    if (!gep->dims.empty() || gep->idxs.size() != 1) continue;
                    auto* index = gep->idxs.front();
                    if (index->getType() != OperandType::IMMEI32 ||
                        static_cast<ImmeI32Operand*>(index)->value != 0)
                        continue;
                    replacements.emplace(gep->res, gep->basePtr);
                    removed.insert(gep);
                }
            }
            replaceUses(function, replacements);
            eraseInstructions(function, removed);
        }

        using StackSlots = std::map<Operand*, StackSlot>;

        StackSlots collectStackSlots(Function& function)
        {
            StackSlots slots;
            auto* entry = function.getBlock(0);
            if (!entry) return slots;
            for (auto* inst : entry->insts)
            {
                if (inst->opcode != Operator::ALLOCA) continue;
                auto* alloca = static_cast<AllocaInst*>(inst);
                if (alloca->dims.empty()) slots.emplace(alloca->res, StackSlot{alloca, {}});
            }
            for (auto& [blockId, block] : function.blocks)
            {
                for (auto* inst : block->insts)
                {
                    visitOperands(*inst, [&](Operand*& value) {
                        auto slot = slots.find(value);
                        if (slot == slots.end()) return;

                        const DataType type = slot->second.alloca->dt;
                        if (inst->opcode == Operator::LOAD)
                        {
                            const auto* load = static_cast<LoadInst*>(inst);
                            if (&value == &load->ptr && load->dt == type)
                            {
                                auto& access = slot->second.accesses[blockId];
                                access.readsBeforeWrite |= !access.writes;
                                return;
                            }
                        }
                        if (inst->opcode == Operator::STORE)
                        {
                            const auto* store = static_cast<StoreInst*>(inst);
                            if (&value == &store->ptr && store->dt == type)
                            {
                                slot->second.accesses[blockId].writes = true;
                                return;
                            }
                        }

                        // 地址逃逸、带偏移的寻址和不同类型的访问都需要保留该栈槽。
                        slots.erase(slot);
                    });
                }
            }
            return slots;
        }

        std::unordered_set<size_t> findLiveInBlocks(const StackSlot& slot, const Analysis::CFG& cfg)
        {
            std::unordered_set<size_t> liveIn;
            std::vector<size_t> work;
            for (auto& [block, access] : slot.accesses)
            {
                if (!access.readsBeforeWrite) continue;
                liveIn.insert(block);
                work.push_back(block);
            }
            // 从块内先读后写的位置反向追溯。前驱写过该槽位时，需求在该处结束。
            while (!work.empty())
            {
                const size_t block = work.back();
                work.pop_back();
                for (size_t pred : cfg.invG_id[block])
                {
                    auto access = slot.accesses.find(pred);
                    if (access != slot.accesses.end() && access->second.writes) continue;
                    if (liveIn.insert(pred).second) work.push_back(pred);
                }
            }
            return liveIn;
        }
    }  // namespace

    void LocalMem2RegPass::runOnFunction(Function& function)
    {
        foldIdentityGEPs(function);
        const auto slots = collectStackSlots(function);
        ValueReplacements current;
        ValueReplacements replacements;
        InstructionSet removed;
        for (auto& [address, slot] : slots)
        {
            if (slot.accesses.size() > 1) continue;
            if (!slot.accesses.empty() && slot.accesses.begin()->second.readsBeforeWrite) continue;
            current.emplace(address, nullptr);
            removed.insert(slot.alloca);
        }
        // 这些候选只在一个块内被访问，顺序扫描时用最近一次 store 的值替代 load。
        if (current.empty()) return;

        for (auto& [blockId, block] : function.blocks)
        {
            for (auto* inst : block->insts)
            {
                if (inst->opcode == Operator::STORE)
                {
                    const auto* store = static_cast<StoreInst*>(inst);
                    auto value = current.find(store->ptr);
                    if (value == current.end()) continue;
                    value->second = resolveValue(store->val, replacements);
                    removed.insert(inst);
                }
                else if (inst->opcode == Operator::LOAD)
                {
                    const auto* load = static_cast<LoadInst*>(inst);
                    auto value = current.find(load->ptr);
                    if (value == current.end()) continue;
                    ASSERT(value->second && "Local mem2reg load must follow a store in its block");
                    replacements.emplace(load->res, value->second);
                    removed.insert(inst);
                }
            }
        }
        eraseInstructions(function, removed);
        replaceUses(function, replacements);
    }

    void Mem2RegPass::runOnFunction(Function& function)
    {
        auto* cfg = Analysis::AM.get<Analysis::CFG>(function);
        if (cfg->id2block.empty()) return;
        const auto slots = collectStackSlots(function);
        if (slots.empty()) return;

        auto* dominance = Analysis::AM.get<Analysis::DomInfo>(function);
        const auto& tree = dominance->getDomTree();
        const auto& frontier = dominance->getDomFrontier();

        using SlotPhi = std::pair<Operand*, PhiInst*>;
        std::vector<std::vector<SlotPhi>> phis(cfg->G_id.size());
        ValueReplacements current;
        ValueReplacements replacements;
        InstructionSet removed;

        for (auto& [address, slot] : slots)
        {
            auto liveIn = findLiveInBlocks(slot, *cfg);
            // 如果活跃性一路传到入口，说明存在未写先读的路径，保留该槽位的访存。
            if (liveIn.count(0)) continue;
            current.emplace(address, nullptr);
            removed.insert(slot.alloca);

            std::vector<size_t> definitions;
            for (auto& [block, access] : slot.accesses)
                if (access.writes) definitions.push_back(block);

            std::unordered_set<size_t> placed;
            while (!definitions.empty())
            {
                const size_t definingBlock = definitions.back();
                definitions.pop_back();
                // 只在变量进入时仍活跃的支配边界处放置 Phi。
                for (size_t join : frontier[definingBlock])
                {
                    if (!liveIn.count(join) || !placed.insert(join).second) continue;
                    auto* result = getRegOperand(function.getNewRegId());
                    auto* phi = new PhiInst(slot.alloca->dt, result);
                    cfg->id2block.at(join)->insertFront(phi);
                    phis[join].emplace_back(address, phi);

                    // 新 Phi 也定义了该变量，将它的所在块纳入下一轮支配边界计算。
                    auto access = slot.accesses.find(join);
                    if (access == slot.accesses.end() || !access->second.writes) definitions.push_back(join);
                }
            }
        }
        if (current.empty()) return;

        std::function<void(size_t)> rename = [&](size_t id) {
            std::vector<std::pair<Operand*, Operand*>> saved;
            auto define = [&](Operand* address, Operand* value) {
                auto& previous = current.at(address);
                saved.emplace_back(address, previous);
                previous = value;
            };
            for (auto& [address, phi] : phis[id]) define(address, phi->res);

            auto* block = cfg->id2block.at(id);
            for (auto* inst : block->insts)
            {
                if (inst->opcode == Operator::STORE)
                {
                    const auto* store = static_cast<StoreInst*>(inst);
                    if (!current.count(store->ptr)) continue;
                    define(store->ptr, resolveValue(store->val, replacements));
                    removed.insert(inst);
                }
                else if (inst->opcode == Operator::LOAD)
                {
                    const auto* load = static_cast<LoadInst*>(inst);
                    auto value = current.find(load->ptr);
                    if (value == current.end()) continue;
                    ASSERT(value->second && "Mem2reg load has no reaching definition");
                    replacements.emplace(load->res, value->second);
                    removed.insert(inst);
                }
            }

            // Phi 的实参取自对应前驱执行完时的值，即使这条边是循环回边。
            for (size_t successor : cfg->G_id[id])
            {
                for (auto& [address, phi] : phis[successor])
                {
                    auto* value = current.at(address);
                    ASSERT(value && "Phi edge has no reaching definition");
                    phi->addIncoming(value, getLabelOperand(id));
                }
            }
            for (size_t child : tree[id]) rename(child);
            // 离开当前支配子树时逆序恢复定义，兄弟子树只能看到共同祖先留下的值。
            for (auto it = saved.rbegin(); it != saved.rend(); ++it) current.at(it->first) = it->second;
        };
        rename(0);

        eraseInstructions(function, removed);
        replaceUses(function, replacements);
    }
}  // namespace ME
