#include <middleend/pass/dead_definitions.h>
#include <middleend/pass/ir_uses.h>
#include <middleend/module/ir_function.h>
#include <vector>

namespace ME
{
    void DeadDefinitionsPass::runOnFunction(Function& function)
    {
        // 例如 t = x * 5，u = t + 9。即使 u 从未被读，第一遍计数时 t 仍有一次使用。
        // removable 从结果找到定义指令，useCount 记录结果还被几个输入位置引用。
        std::unordered_map<Operand*, Instruction*> removable;
        std::unordered_map<Operand*, size_t> useCount;
        const UseVisitor countUse = [&](Operand*& value) {
            // 只给虚拟寄存器计数，常量和全局符号没有需要在本函数内回收的定义指令。
            if (value->getType() == OperandType::REG) ++useCount[value];
        };
        for (auto& [id, block] : function.blocks)
        {
            for (auto* inst : block->insts)
            {
                // 先统计所有指令的输入，再筛选哪些结果可以删除。即使 putint 本身不删，
                // 它使用的参数也要计数，否则产生该参数的加法可能被错误删除。
                auto* definition = visitOperands(*inst, countUse);
                // 调用即使没有结果使用者也可能有副作用，必须保留。
                // 写内存与终结指令没有结果定义。框架的普通 load 没有 volatile 语义。
                // dead_definitions.sy 中第二次 getint 的结果虽未使用，调用仍要消耗一次输入。
                if (definition && inst->opcode != Operator::CALL) removable.emplace(definition, inst);
            }
        }

        // 等所有基本块扫描完毕再找零引用结果，避免漏掉后继块和循环回边上的使用。
        std::vector<Instruction*> work;
        for (auto& [value, inst] : removable)
            // 没有任何使用记录时，useCount[value] 默认得到 0，例子中的 u 会先进入工作列表。
            if (useCount[value] == 0) work.push_back(inst);

        InstructionSet removed;
        // 删除一条指令就撤销它对输入的引用。引用数归零时，把对应定义加入工作列表。
        const UseVisitor dropUse = [&](Operand*& value) {
            // 对 x * x，要按两个操作数位置各减一次，和计数时的两次访问一一对应。
            // 只在计数降到 0 的那次检查定义，仍被其他指令引用的输入要保留。
            if (value->getType() != OperandType::REG || --useCount.at(value) != 0) return;
            // 形参或调用结果也能变成零引用，但不在可删除定义表里。
            auto it = removable.find(value);
            if (it != removable.end()) work.push_back(it->second);
        };
        while (!work.empty())
        {
            auto* inst = work.back();
            work.pop_back();
            removed.insert(inst);
            // 删除 u 的使用关系会让 t 的计数从 1 降到 0，下一轮就能继续处理那条乘法。
            visitOperands(*inst, dropUse);
        }
        // 等输入都访问完再释放指令，工作列表中的指针在处理期间始终有效。
        eraseInstructions(function, removed);
    }
}  // namespace ME
