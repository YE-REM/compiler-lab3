#include <middleend/pass/mem2reg.h>
#include <middleend/pass/ir_uses.h>
#include <middleend/module/ir_function.h>
#include <map>

namespace ME
{
    namespace
    {
        // 同一个栈槽在不同块内分别记录访问顺序。writes 表示本块已有写入，
        // readsBeforeWrite 表示至少一次读取需要块入口的旧值，只有读取、没有写入时也成立。
        struct BlockAccess
        {
            bool writes = false;
            bool readsBeforeWrite = false;
        };

        // alloca 在入口分配一个存储位置，结果操作数代表地址。accesses 只记录实际读写过它的块，
        // 因此地址分配在入口而所有访问都在循环体时，访问块的数量仍为 1。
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
                    // 例如 q = getelementptr i32, ptr p, i32 0，按一个 i32 的步长前进 0 个元素，q 与 p 同址。
                    // 这里只识别无数组维度、单下标的形式，多个下标中首项为 0 并不能说明后续偏移也为 0。
                    if (!gep->dims.empty() || gep->idxs.size() != 1) continue;
                    auto* index = gep->idxs.front();
                    // 先确认下标是 i32 立即数再取它的值。动态下标即使某一轮恰好为 0，也不能直接折叠。
                    if (index->getType() != OperandType::IMMEI32 ||
                        static_cast<ImmeI32Operand*>(index)->value != 0)
                        continue;
                    // 将后面的 load q、store v, q 等改为直接使用 p。这里仅消去地址计算，不读取或改写内存。
                    replacements.emplace(gep->res, gep->basePtr);
                    removed.insert(gep);
                }
            }
            // 若多个零偏移 GEP 首尾相接，统一替换可沿地址链一次追到最初的基址。
            replaceUses(function, replacements);
            eraseInstructions(function, removed);
        }

        // 同名局部变量可以属于不同作用域。用 alloca 产生的地址区分存储位置，不依赖源码变量名。
        using StackSlots = std::map<Operand*, StackSlot>;

        StackSlots collectStackSlots(Function& function)
        {
            StackSlots slots;
            // 只考虑入口分配的槽，保证在一次函数调用中访问的是同一份存储。全局地址和传入指针都不在此列。
            auto* entry = function.getBlock(0);
            if (!entry) return slots;
            for (auto* inst : entry->insts)
            {
                if (inst->opcode != Operator::ALLOCA) continue;
                auto* alloca = static_cast<AllocaInst*>(inst);
                // 无维度的标量槽只需记录一个当前值。数组的不同下标能同时保存不同的值，不能共用这一个值。
                if (alloca->dims.empty()) slots.emplace(alloca->res, StackSlot{alloca, {}});
            }
            // 必须检查全部使用处。即使前几处都是直接读写，只要另一个块把地址传出，也要放弃提升整个槽。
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
                            // 比较字段本身的地址，确认正在访问 load 的指针位置，并要求读出类型与分配类型相同。
                            if (&value == &load->ptr && load->dt == type)
                            {
                                auto& access = slot->second.accesses[blockId];
                                // 一旦发现先读后写，就要保留这个事实。块尾再次读取已写入的值，不能抵消块首对旧值的需求。
                                access.readsBeforeWrite |= !access.writes;
                                return;
                            }
                        }
                        if (inst->opcode == Operator::STORE)
                        {
                            const auto* store = static_cast<StoreInst*>(inst);
                            // store v, p 对 p 是直接写入。若 p 出现在 store p, q 的值位置，地址会被存到别处，
                            // 此时 &value 对应 store->val，必须落到下面的排除逻辑。
                            if (&value == &store->ptr && store->dt == type)
                            {
                                slot->second.accesses[blockId].writes = true;
                                return;
                            }
                        }

                        // 地址逃逸、带偏移的寻址和不同类型的访问都需要保留该栈槽。
                        // 例如把地址传给函数后，对方可能间接更新它。只追踪原函数里可见的 store 就可能读到旧值。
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
        // current 按栈槽地址记录当前内容，replacements 按旧 load 的结果名记录该次读取应使用的值。
        ValueReplacements current;
        ValueReplacements replacements;
        InstructionSet removed;
        for (auto& [address, slot] : slots)
        {
            // 读写分散到多个块时，要沿实际路径寻找定义，不能把块编号的先后当成执行顺序。
            // 即使只在循环体内访问，先读后写也可能依赖上一轮。未访问的空槽则可直接删除。
            if (slot.accesses.size() > 1) continue;
            if (!slot.accesses.empty() && slot.accesses.begin()->second.readsBeforeWrite) continue;
            // nullptr 表示尚未扫描到写入。通过前面的检查后，每次读取之前都能在本块找到对应写入。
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
                    // 例如 y = x，若右侧对 x 的 load 已可替换，直接把它真正读到的值登记给 y。
                    value->second = resolveValue(store->val, replacements);
                    removed.insert(inst);
                }
                else if (inst->opcode == Operator::LOAD)
                {
                    const auto* load = static_cast<LoadInst*>(inst);
                    auto value = current.find(load->ptr);
                    if (value == current.end()) continue;
                    ASSERT(value->second && "Local mem2reg load must follow a store in its block");
                    // 记录这一刻的值。即使稍后另一次 store 更新了 current，前面的读取仍应保留原来的结果。
                    replacements.emplace(load->res, value->second);
                    removed.insert(inst);
                }
            }
        }
        // 扫描完再删掉已提升槽及其读写指令。旧 load 的结果可能在其他块使用，替换要覆盖整个函数。
        eraseInstructions(function, removed);
        replaceUses(function, replacements);
    }
}  // namespace ME
