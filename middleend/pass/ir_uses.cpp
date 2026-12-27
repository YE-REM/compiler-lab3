#include <middleend/pass/ir_uses.h>
#include <middleend/module/ir_function.h>
#include <algorithm>

namespace ME
{
    namespace
    {
        // 对每条指令，把读取的操作数逐个交给 use，再把本条指令定义的结果返回给调用者。
        // 两个方向必须分开。若把等号左边也算一次使用，任何定义的引用数都不会降到 0。
        class OperandVisitor final : public InsVisitor_t<Operand*, const UseVisitor&>
        {
          public:
            Operand* visit(LoadInst& inst, const UseVisitor& use) override
            {
                // v = load p 读取地址 p 所指的内容。输入是地址，结果 v 是本次读出的值。
                use(inst.ptr);
                return inst.res;
            }

            Operand* visit(StoreInst& inst, const UseVisitor& use) override
            {
                // store v, p 同时使用目标地址 p 和待写值 v，写完只有内存发生变化。
                // 分别传字段引用，让 Mem2Reg 能辨别某个指针被写入内存，还是充当写入的地址。
                use(inst.ptr);
                use(inst.val);
                return nullptr;
            }

            Operand* visit(ArithmeticInst& inst, const UseVisitor& use) override
            {
                // 整数、浮点、移位等二元运算都读两个位置。即使左右同为 x，也要调用 use 两次。
                use(inst.lhs);
                use(inst.rhs);
                return inst.res;
            }

            Operand* visit(IcmpInst& inst, const UseVisitor& use) override
            {
                // 整数比较使用两侧数值，条件码如 slt 固定在指令里，结果是供后续使用的 i1。
                use(inst.lhs);
                use(inst.rhs);
                return inst.res;
            }

            Operand* visit(FcmpInst& inst, const UseVisitor& use) override
            {
                // 浮点比较同样产生 i1。决定怎样处理 NaN 的谓词保留在原指令中。
                use(inst.lhs);
                use(inst.rhs);
                return inst.res;
            }

            // 此处 alloca 的类型和维度是指令属性。它定义一个新地址，不读取其他寄存器。
            Operand* visit(AllocaInst& inst, const UseVisitor&) override { return inst.res; }

            Operand* visit(BrCondInst& inst, const UseVisitor& use) override
            {
                // 条件跳转只消费布尔条件。真、假目标属于控制流边，替换数值时不能改动块标签。
                use(inst.cond);
                return nullptr;
            }

            // 无条件跳转只有目标块，没有需要计数的输入值，也不定义结果。
            Operand* visit(BrUncondInst&, const UseVisitor&) override { return nullptr; }

            Operand* visit(GlbVarDeclInst& inst, const UseVisitor& use) override
            {
                // 全局声明若带标量初值就访问该字段。全局名称不属于函数内的 SSA 结果。
                if (inst.init) use(inst.init);
                return nullptr;
            }

            Operand* visit(CallInst& inst, const UseVisitor& use) override
            {
                // 逐个处理实参值，保留原实参类型和位置。传给函数的指针也可能使局部地址逃逸。
                // 有返回值的调用能定义结果，void 调用的 res 字段为空。调用的副作用另由删除规则判断。
                for (auto& [type, value] : inst.args) use(value);
                return inst.res;
            }

            // 函数声明和定义描述接口，形参由调用者提供，不当成本函数内某条运算指令的结果。
            Operand* visit(FuncDeclInst&, const UseVisitor&) override { return nullptr; }
            Operand* visit(FuncDefInst&, const UseVisitor&) override { return nullptr; }

            Operand* visit(RetInst& inst, const UseVisitor& use) override
            {
                // ret 的 res 是要交还给调用者的输入值。ret void 不读值，两种返回都不再定义新值。
                if (inst.res) use(inst.res);
                return nullptr;
            }

            Operand* visit(GEPInst& inst, const UseVisitor& use) override
            {
                // p = GEP a, i 需要同时追踪基址 a 和下标 i。即使 i 来自另一个块，替换时也不能漏掉。
                // GEP 只定义计算得到的地址，读取该地址中的元素还需要后续 load。
                use(inst.basePtr);
                for (auto& index : inst.idxs) use(index);
                return inst.res;
            }

            Operand* visit(SI2FPInst& inst, const UseVisitor& use) override
            {
                // 有符号整数转浮点，src 是转换前的整数，dest 承接浮点结果。
                use(inst.src);
                return inst.dest;
            }

            Operand* visit(FP2SIInst& inst, const UseVisitor& use) override
            {
                // 浮点转有符号整数，访问方向仍为 src 到 dest，不能因为转换方向相反而交换字段。
                use(inst.src);
                return inst.dest;
            }

            Operand* visit(ZextInst& inst, const UseVisitor& use) override
            {
                // 零扩展只读取原值，源位宽和目标位宽是类型信息，不是额外的操作数。
                use(inst.src);
                return inst.dest;
            }

            Operand* visit(PhiInst& inst, const UseVisitor& use) override
            {
                // Phi 的值来自前驱边，标签是控制流标记，不参与值的替换和引用计数。
                // 若两个前驱都传来同一个值，仍有两处引用。删除或改写这条 Phi 时要覆盖两条边。
                for (auto& [label, value] : inst.incomingVals) use(value);
                return inst.res;
            }
        };
    }  // namespace

    Operand* visitOperands(Instruction& inst, const UseVisitor& use)
    {
        // 由访问者分派到具体指令类型，引用计数、栈槽分析和替换使用处共用上面的字段规则。
        OperandVisitor visitor;
        return apply(visitor, inst, use);
    }

    Operand* resolveValue(Operand* value, const ValueReplacements& replacements)
    {
        // 例如先把一次 load 的结果 r3 改成 r2，后来又发现 r2 可改成 r1。
        // 仅查一次会留下已被删除的 r2。这里一直追到 r1，要求调用者建立的替换关系没有环。
        auto it = replacements.find(value);
        while (it != replacements.end())
        {
            value = it->second;
            it = replacements.find(value);
        }
        return value;
    }

    void replaceUses(Function& function, const ValueReplacements& replacements)
    {
        if (replacements.empty()) return;
        // 先收齐整个函数的替换关系，再扫描使用处。循环头可能排在产生回边值的循环体前面，
        // 这样即使先访问 Phi，也能把尚未在本轮扫描中遇到的回边定义替换干净。
        const UseVisitor use = [&](Operand*& value) { value = resolveValue(value, replacements); };
        for (auto& [id, block] : function.blocks)
            for (auto* inst : block->insts) visitOperands(*inst, use);
    }

    void eraseInstructions(Function& function, const InstructionSet& removed)
    {
        if (removed.empty()) return;
        for (auto& [id, block] : function.blocks)
        {
            auto& insts = block->insts;
            // remove_if 把保留的指针按原顺序移到前面，返回逻辑末尾。谓词释放待删指令对象，
            // 后面的 erase 再缩短指针容器，不能对尾部的指针逐个重复释放。
            auto end = std::remove_if(insts.begin(), insts.end(), [&](Instruction* inst) {
                if (!removed.count(inst)) return false;
                delete inst;
                return true;
            });
            insts.erase(end, insts.end());
        }
    }
}  // namespace ME
