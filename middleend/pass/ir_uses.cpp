#include <middleend/pass/ir_uses.h>
#include <middleend/module/ir_function.h>
#include <algorithm>

namespace ME
{
    namespace
    {
        class OperandVisitor final : public InsVisitor_t<Operand*, const UseVisitor&>
        {
          public:
            Operand* visit(LoadInst& inst, const UseVisitor& use) override
            {
                use(inst.ptr);
                return inst.res;
            }

            Operand* visit(StoreInst& inst, const UseVisitor& use) override
            {
                use(inst.ptr);
                use(inst.val);
                return nullptr;
            }

            Operand* visit(ArithmeticInst& inst, const UseVisitor& use) override
            {
                use(inst.lhs);
                use(inst.rhs);
                return inst.res;
            }

            Operand* visit(IcmpInst& inst, const UseVisitor& use) override
            {
                use(inst.lhs);
                use(inst.rhs);
                return inst.res;
            }

            Operand* visit(FcmpInst& inst, const UseVisitor& use) override
            {
                use(inst.lhs);
                use(inst.rhs);
                return inst.res;
            }

            Operand* visit(AllocaInst& inst, const UseVisitor&) override { return inst.res; }

            Operand* visit(BrCondInst& inst, const UseVisitor& use) override
            {
                use(inst.cond);
                return nullptr;
            }

            Operand* visit(BrUncondInst&, const UseVisitor&) override { return nullptr; }

            Operand* visit(GlbVarDeclInst& inst, const UseVisitor& use) override
            {
                if (inst.init) use(inst.init);
                return nullptr;
            }

            Operand* visit(CallInst& inst, const UseVisitor& use) override
            {
                for (auto& [type, value] : inst.args) use(value);
                return inst.res;
            }

            Operand* visit(FuncDeclInst&, const UseVisitor&) override { return nullptr; }
            Operand* visit(FuncDefInst&, const UseVisitor&) override { return nullptr; }

            Operand* visit(RetInst& inst, const UseVisitor& use) override
            {
                if (inst.res) use(inst.res);
                return nullptr;
            }

            Operand* visit(GEPInst& inst, const UseVisitor& use) override
            {
                use(inst.basePtr);
                for (auto& index : inst.idxs) use(index);
                return inst.res;
            }

            Operand* visit(SI2FPInst& inst, const UseVisitor& use) override
            {
                use(inst.src);
                return inst.dest;
            }

            Operand* visit(FP2SIInst& inst, const UseVisitor& use) override
            {
                use(inst.src);
                return inst.dest;
            }

            Operand* visit(ZextInst& inst, const UseVisitor& use) override
            {
                use(inst.src);
                return inst.dest;
            }

            Operand* visit(PhiInst& inst, const UseVisitor& use) override
            {
                // Phi 的值来自前驱边，标签是控制流标记，不参与值的替换和引用计数。
                for (auto& [label, value] : inst.incomingVals) use(value);
                return inst.res;
            }
        };
    }  // namespace

    Operand* visitOperands(Instruction& inst, const UseVisitor& use)
    {
        OperandVisitor visitor;
        return apply(visitor, inst, use);
    }

    Operand* resolveValue(Operand* value, const ValueReplacements& replacements)
    {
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
            auto end = std::remove_if(insts.begin(), insts.end(), [&](Instruction* inst) {
                if (!removed.count(inst)) return false;
                delete inst;
                return true;
            });
            insts.erase(end, insts.end());
        }
    }
}  // namespace ME
