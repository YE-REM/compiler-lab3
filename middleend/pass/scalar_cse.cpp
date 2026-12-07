#include <middleend/pass/scalar_cse.h>
#include <middleend/pass/analysis/dominfo.h>
#include <middleend/pass/ir_uses.h>
#include <cstdint>
#include <map>
#include <optional>
#include <tuple>

namespace ME
{
    namespace
    {
        using Expression = std::tuple<Operator, DataType, DataType, int, std::uintptr_t, std::uintptr_t>;

        Expression key(Operator op, DataType source, DataType result, int predicate, Operand* lhs,
            Operand* rhs = nullptr, bool commutative = false)
        {
            // 寄存器与立即数由 OperandFactory 统一管理，同一函数内可用其身份构造表达式键。
            auto left = reinterpret_cast<std::uintptr_t>(lhs);
            auto right = reinterpret_cast<std::uintptr_t>(rhs);
            if (commutative && right < left) std::swap(left, right);
            return {op, source, result, predicate, left, right};
        }

        std::optional<Expression> scalarExpression(Instruction& inst)
        {
            const auto op = inst.opcode;
            switch (op)
            {
                case Operator::ADD:
                case Operator::SUB:
                case Operator::MUL:
                case Operator::DIV:
                case Operator::MOD:
                case Operator::BITAND:
                case Operator::BITXOR:
                case Operator::SHL:
                case Operator::ASHR:
                case Operator::LSHR:
                case Operator::FADD:
                case Operator::FSUB:
                case Operator::FMUL:
                case Operator::FDIV:
                {
                    const auto& bin = static_cast<ArithmeticInst&>(inst);
                    const bool commutative =
                        op == Operator::ADD || op == Operator::MUL || op == Operator::BITAND || op == Operator::BITXOR;
                    return key(op, bin.dt, bin.dt, 0, bin.lhs, bin.rhs, commutative);
                }
                case Operator::ICMP:
                {
                    const auto& cmp = static_cast<IcmpInst&>(inst);
                    const bool symmetric = cmp.cond == ICmpOp::EQ || cmp.cond == ICmpOp::NE;
                    return key(op, cmp.dt, DataType::I1, static_cast<int>(cmp.cond), cmp.lhs, cmp.rhs, symmetric);
                }
                case Operator::FCMP:
                {
                    const auto& cmp = static_cast<FcmpInst&>(inst);
                    return key(op, cmp.dt, DataType::I1, static_cast<int>(cmp.cond), cmp.lhs, cmp.rhs);
                }
                case Operator::ZEXT:
                {
                    const auto& cast = static_cast<ZextInst&>(inst);
                    return key(op, cast.from, cast.to, 0, cast.src);
                }
                case Operator::SITOFP:
                    return key(op, DataType::I32, DataType::F32, 0, static_cast<SI2FPInst&>(inst).src);
                case Operator::FPTOSI:
                    return key(op, DataType::F32, DataType::I32, 0, static_cast<FP2SIInst&>(inst).src);
                default: return std::nullopt;
            }
        }
    }  // namespace

    void ScalarCSEPass::runOnFunction(Function& function)
    {
        if (function.blocks.empty()) return;
        const auto& tree = Analysis::AM.get<Analysis::DomInfo>(function)->getDomTree();

        std::map<Expression, Operand*> available;
        ValueReplacements replacements;
        InstructionSet removed;
        const UseVisitor canonicalize = [&](Operand*& use) { use = resolveValue(use, replacements); };

        // 沿支配树查找已有表达式。同一块内先出现的定义也可供其后指令复用。
        std::function<void(size_t)> walk = [&](size_t id) {
            std::vector<Expression> added;
            for (auto* inst : function.getBlock(id)->insts)
            {
                auto* definition = visitOperands(*inst, canonicalize);
                if (!definition) continue;
                const auto expression = scalarExpression(*inst);
                if (!expression) continue;

                auto [it, inserted] = available.emplace(*expression, definition);
                if (inserted)
                    added.push_back(*expression);
                else
                {
                    replacements.emplace(definition, it->second);
                    removed.insert(inst);
                }
            }
            for (size_t child : tree[id]) walk(child);
            // 回溯时清除当前块登记的表达式，兄弟分支之间不会错误共享结果。
            for (const auto& expression : added) available.erase(expression);
        };
        walk(0);

        eraseInstructions(function, removed);
        // Phi 的边输入可能先于对应定义被访问，因此最后统一替换一遍输入。
        replaceUses(function, replacements);
    }
}  // namespace ME
