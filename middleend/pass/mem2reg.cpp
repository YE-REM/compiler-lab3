#include <middleend/pass/mem2reg.h>
#include <middleend/pass/ir_uses.h>
#include <middleend/pass/analysis/dominfo.h>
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

        // 对单个栈槽求入口活跃块。如果从块入口出发，存在一条路径在覆盖旧值前就会读取它，
        // 该块入口就必须知道旧值。中间只负责跳转、从不访问栈槽的块也可能满足这个条件。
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
                    // 前驱的最后一次写入已经提供后继所需的值。若前驱自己也先读后写，它会独立出现在初始工作表中。
                    if (access != slot.accesses.end() && access->second.writes) continue;
                    // 只在首次加入时向前传播，循环回边再次遇到同一块时就能停止。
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

    void Mem2RegPass::runOnFunction(Function& function)
    {
        // 局部提升已消去一批访存，重新收集现存的槽和读写块。没有候选时就无需请求支配分析。
        auto* cfg = Analysis::AM.get<Analysis::CFG>(function);
        if (cfg->id2block.empty()) return;
        const auto slots = collectStackSlots(function);
        if (slots.empty()) return;

        // 支配树回答哪些定义在到达当前块前一定执行过。支配边界标出从不同路径到来的定义可能汇合的位置。
        // 后面先按边界放置 Phi，再沿树遍历，为每个使用处选择正确的定义。
        auto* dominance = Analysis::AM.get<Analysis::DomInfo>(function);
        const auto& tree = dominance->getDomTree();
        const auto& frontier = dominance->getDomFrontier();

        // 按块号索引，只登记本轮为栈槽新增的 Phi，同时记住它代表哪个地址。
        // 统一返回等步骤原有的 Phi 没有对应的栈槽，只需在最后更新其输入值。
        using SlotPhi = std::pair<Operand*, PhiInst*>;
        std::vector<std::vector<SlotPhi>> phis(cfg->G_id.size());
        ValueReplacements current;
        ValueReplacements replacements;
        InstructionSet removed;

        for (auto& [address, slot] : slots)
        {
            auto liveIn = findLiveInBlocks(slot, *cfg);
            // 如果活跃性一路传到入口，说明存在未写先读的路径，保留该槽位的访存。
            // 例如只有 if 的真分支给 x 赋值，汇合后却无条件读 x。不能擅自为假分支补 0。
            if (liveIn.count(0)) continue;
            current.emplace(address, nullptr);
            removed.insert(slot.alloca);

            // 从所有写过该槽的块出发。同一块内多次写入时，只有最后一次写入能沿出边传给后继。
            std::vector<size_t> definitions;
            for (auto& [block, access] : slot.accesses)
                if (access.writes) definitions.push_back(block);

            // placed 对每个槽单独去重。同一汇合块里，x 和 y 各自可能需要一条 Phi。
            std::unordered_set<size_t> placed;
            while (!definitions.empty())
            {
                const size_t definingBlock = definitions.back();
                definitions.pop_back();
                // 只在变量进入时仍活跃的支配边界处放置 Phi。
                for (size_t join : frontier[definingBlock])
                {
                    // 例如 if 的两边分别给 x 赋 7 和 13，同一汇合块可能从两边的支配边界找到两次。
                    // 若汇合后先执行 x = 0 才读取，旧值不再活跃，连第一条 Phi 也不需要。
                    if (!liveIn.count(join) || !placed.insert(join).second) continue;
                    // 提前分配一个新的 SSA 结果名并把 Phi 放在块首。此时循环体的值可能还未知，
                    // 先让循环头的比较指令能引用该结果，具体输入留到重命名时按前驱边填写。
                    auto* result = getRegOperand(function.getNewRegId());
                    auto* phi = new PhiInst(slot.alloca->dt, result);
                    cfg->id2block.at(join)->insertFront(phi);
                    phis[join].emplace_back(address, phi);

                    // 新 Phi 也定义了该变量，将它的所在块纳入下一轮支配边界计算。
                    auto access = slot.accesses.find(join);
                    // 若汇合块本身已有 store，它在最初就已列为定义块，无需再次加入工作表。
                    if (access == slot.accesses.end() || !access->second.writes) definitions.push_back(join);
                }
            }
        }
        if (current.empty()) return;

        // 沿支配树深入时，current 记录当前路径上每个槽最近的定义。saved 只记录本块覆盖过的值，
        // 例如同一块把 x 从 a 改成 b 再改成 c，离开时按 c 到 b、b 到 a 的顺序恢复。
        std::function<void(size_t)> rename = [&](size_t id) {
            std::vector<std::pair<Operand*, Operand*>> saved;
            auto define = [&](Operand* address, Operand* value) {
                auto& previous = current.at(address);
                saved.emplace_back(address, previous);
                previous = value;
            };
            // 先登记块首 Phi 的结果。块内第一次 store 之前的 load 应使用合并后的值，而非某一条分支的值。
            for (auto& [address, phi] : phis[id]) define(address, phi->res);

            auto* block = cfg->id2block.at(id);
            for (auto* inst : block->insts)
            {
                if (inst->opcode == Operator::STORE)
                {
                    const auto* store = static_cast<StoreInst*>(inst);
                    if (!current.count(store->ptr)) continue;
                    // 顺序处理本块的写入。只有获准提升的地址才更新 current，数组或逃逸地址的写入原样保留。
                    define(store->ptr, resolveValue(store->val, replacements));
                    removed.insert(inst);
                }
                else if (inst->opcode == Operator::LOAD)
                {
                    const auto* load = static_cast<LoadInst*>(inst);
                    auto value = current.find(load->ptr);
                    if (value == current.end()) continue;
                    // 入口活跃性筛选已排除未写先读的路径。若这里仍没有定义，应检查 Phi 的放置和支配树遍历。
                    ASSERT(value->second && "Mem2reg load has no reaching definition");
                    replacements.emplace(load->res, value->second);
                    removed.insert(inst);
                }
            }

            // Phi 的实参取自对应前驱执行完时的值，即使这条边是循环回边。
            // 例如 i 从 0 开始循环，入口块给循环头送入 0，循环体送入 i + 1。
            // 两条边都指向同一条 Phi，具体选哪一项由运行时刚经过的前驱决定。
            for (size_t successor : cfg->G_id[id])
            {
                for (auto& [address, phi] : phis[successor])
                {
                    auto* value = current.at(address);
                    ASSERT(value && "Phi edge has no reaching definition");
                    // 标签取当前前驱块 id。即使值在更早的支配块里定义，也要标出真正通向后继的这一条边。
                    phi->addIncoming(value, getLabelOperand(id));
                }
            }
            // 按控制流边填写输入，按支配树边递归。这样既能处理回边，也不会沿循环反复进入同一个块。
            for (size_t child : tree[id]) rename(child);
            // 离开当前支配子树时逆序恢复定义，兄弟子树只能看到共同祖先留下的值。
            for (auto it = saved.rbegin(); it != saved.rend(); ++it) current.at(it->first) = it->second;
        };
        rename(0);

        // 只回退 current 中的临时状态。每个 SSA 结果名的替换关系在全函数有效，最后连同旧 Phi 的输入一起改写。
        eraseInstructions(function, removed);
        replaceUses(function, replacements);
    }
}  // namespace ME
