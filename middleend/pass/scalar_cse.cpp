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
        // 表达式键依次记录操作码、输入类型、结果类型、比较谓词、左右操作数的身份。
        // 结果寄存器不入键。即使 r1、r2 名字不同，r1 = a + b 和 r2 = a + b 也在算同一个值。
        using Expression = std::tuple<Operator, DataType, DataType, int, std::uintptr_t, std::uintptr_t>;

        Expression key(Operator op, DataType source, DataType result, int predicate, Operand* lhs,
            Operand* rhs = nullptr, bool commutative = false)
        {
            // 寄存器与立即数由 OperandFactory 统一管理，同一函数内可用其身份构造表达式键。
            // 这里排序的是编译器中 Operand 对象的地址，与程序运行时 a、b 的数值大小无关。
            auto left = reinterpret_cast<std::uintptr_t>(lhs);
            auto right = reinterpret_cast<std::uintptr_t>(rhs);
            // 只对允许交换的运算统一键的顺序，让 a*b 与 b*a 命中同一项。原指令的左右输入保持原样。
            if (commutative && right < left) std::swap(left, right);
            return {op, source, result, predicate, left, right};
        }

        // 这一步只回答两条指令是否计算同一表达式。能否在当前位置使用旧值，还要检查支配关系。
        // 没有比较条件时谓词填 0。单输入的转换把源值放在 lhs，空出的 rhs 使用默认值 nullptr。
        std::optional<Expression> scalarExpression(Instruction& inst)
        {
            const auto op = inst.opcode;
            switch (op)
            {
                // 下面的二元运算都由 ArithmeticInst 保存，连续的 case 共用取出类型和两个输入的代码。
                // ADD 和 MUL 允许交换整数操作数。SUB 必须保留方向，例如 7-2 与 2-7 的符号相反。
                case Operator::ADD:
                case Operator::SUB:
                case Operator::MUL:
                // DIV 取有符号整数商，MOD 取余数。7 / 2 得 3，7 % 2 得 1，操作码和输入顺序都要保留。
                case Operator::DIV:
                case Operator::MOD:
                // 按位与、按位异或逐位对称，a & mask 和 mask & a 可以共用结果，异或也一样。
                case Operator::BITAND:
                case Operator::BITXOR:
                // 移位的左边是待移位的数，右边是位数。SHL 左移补零，ASHR 右移补符号位，LSHR 右移补零。
                // 例如 i32 的 -1 右移一位，ASHR 仍得 -1，LSHR 得 0x7fffffff，不能跨操作码复用。
                case Operator::SHL:
                case Operator::ASHR:
                case Operator::LSHR:
                // 浮点减法和除法有方向。本实现对浮点加法、乘法也保守地按原顺序匹配，
                // 因此能复用第二次 x+y，但不会据此合并 y+x。这里也不重排括号，以免改变舍入结果。
                case Operator::FADD:
                case Operator::FSUB:
                case Operator::FMUL:
                case Operator::FDIV:
                {
                    const auto& bin = static_cast<ArithmeticInst&>(inst);
                    // 共用一个分支只表示指令布局相同。能在构造键时换序的只有下列四种整数运算。
                    const bool commutative =
                        op == Operator::ADD || op == Operator::MUL || op == Operator::BITAND || op == Operator::BITXOR;
                    // 二元算术的输入和结果类型都是 bin.dt，与下方返回 i1 的比较指令不同。
                    return key(op, bin.dt, bin.dt, 0, bin.lhs, bin.rhs, commutative);
                }
                case Operator::ICMP:
                {
                    // 谓词记录比较关系。a == b 和 a != b 都可各自交换左右，但二者不能互相替换。
                    // a < b 若换序必须同时改成 b > a。这里不改写谓词，大小比较保留原顺序，
                    // 同时区分有符号的 slt 与无符号的 ult。cmp.dt 标出输入类型，比较结果固定为 i1。
                    const auto& cmp = static_cast<IcmpInst&>(inst);
                    const bool symmetric = cmp.cond == ICmpOp::EQ || cmp.cond == ICmpOp::NE;
                    return key(op, cmp.dt, DataType::I1, static_cast<int>(cmp.cond), cmp.lhs, cmp.rhs, symmetric);
                }
                case Operator::FCMP:
                {
                    // 浮点比较还要区分 NaN 的处理。例如遇到 NaN 时，oeq 为假而 ueq 为真。
                    // 完整保留浮点谓词和输入顺序，即使是相等比较也不套用上面的整数交换规则。
                    const auto& cmp = static_cast<FcmpInst&>(inst);
                    return key(op, cmp.dt, DataType::I1, static_cast<int>(cmp.cond), cmp.lhs, cmp.rhs);
                }
                case Operator::ZEXT:
                {
                    // 零扩展在高位补 0，例如把条件 i1 的真值扩成 i32 的 1。
                    // 同一个输入扩成不同位宽会产生不同类型的结果，所以源类型和目标类型都要比较。
                    const auto& cast = static_cast<ZextInst&>(inst);
                    return key(op, cast.from, cast.to, 0, cast.src);
                }
                case Operator::SITOFP:
                    // 本项目的有符号整数转浮点固定为 i32 → float，数值较大时可能发生舍入。
                    return key(op, DataType::I32, DataType::F32, 0, static_cast<SI2FPInst&>(inst).src);
                case Operator::FPTOSI:
                    // float → i32 在可表示范围内向零截断，例如 -3.75 得到 -3。
                    // 这里只复用同方向、同输入的转换，不能把来回两次转换当成恒等操作。
                    return key(op, DataType::F32, DataType::I32, 0, static_cast<FP2SIInst&>(inst).src);
                // 未列出的指令不构造键。两次 load 之间可能有写入，两次 getint 调用会分别消耗输入。
                // GEP 还涉及元素布局与多级下标，Phi 的输入还取决于前驱边，都不按上述二元键比较。
                default: return std::nullopt;
            }
        }
    }  // namespace

    void ScalarCSEPass::runOnFunction(Function& function)
    {
        if (function.blocks.empty()) return;
        // 支配树中的祖先块在到达当前块的每条路径上都会经过。按块号遍历没有这个保证。
        const auto& tree = Analysis::AM.get<Analysis::DomInfo>(function)->getDomTree();

        // available 只保存当前路径可用的“表达式 → 定义”。replacements 保存整个函数的
        // “重复结果 → 保留结果”，供后续指令及最后统一改写使用处时查询。
        std::map<Expression, Operand*> available;
        ValueReplacements replacements;
        InstructionSet removed;
        const UseVisitor canonicalize = [&](Operand*& use) { use = resolveValue(use, replacements); };

        // 沿支配树查找已有表达式。同一块内先出现的定义也可供其后指令复用。
        std::function<void(size_t)> walk = [&](size_t id) {
            // 只记本块新插入的键，退出本块时不能误删从祖先继承的结果。
            std::vector<Expression> added;
            for (auto* inst : function.getBlock(id)->insts)
            {
                // 先把输入沿替换链追到保留值。若 t2 已换成 t1，t2+1 才能与 t1+1 匹配。
                // 即便是没有结果的 store、ret，也要先改写它们用到的值，再跳过表达式匹配。
                auto* definition = visitOperands(*inst, canonicalize);
                if (!definition) continue;
                const auto expression = scalarExpression(*inst);
                if (!expression) continue;

                // 第一次遇到就登记结果。再次命中时保留原定义，把这次的结果重定向到它。
                auto [it, inserted] = available.emplace(*expression, definition);
                if (inserted)
                    added.push_back(*expression);
                else
                {
                    replacements.emplace(definition, it->second);
                    removed.insert(inst);
                }
            }
            // scalar_cse.sy 的 dominated 在分支前算过 a*b，两边都能复用它。
            // siblings 只在各自分支里计算，走另一条路时前一个乘积并不存在。
            for (size_t child : tree[id]) walk(child);
            // 回溯时清除当前块登记的表达式，兄弟分支之间不会错误共享结果。
            for (const auto& expression : added) available.erase(expression);
        };
        walk(0);

        // 遍历时只登记待删项，避免在扫描指令容器时使迭代器失效。
        eraseInstructions(function, removed);
        // Phi 的边输入可能先于对应定义被访问，因此最后统一替换一遍输入。
        // 例如先访问循环头的 Phi，走到循环体才知道回边传来的乘积可以换成另一个值。
        replaceUses(function, replacements);
    }
}  // namespace ME
