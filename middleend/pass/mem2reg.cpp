#include <middleend/pass/mem2reg.h>
#include <middleend/pass/ir_uses.h>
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
}  // namespace ME
