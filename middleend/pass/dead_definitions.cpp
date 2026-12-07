#include <middleend/pass/dead_definitions.h>
#include <middleend/pass/ir_uses.h>
#include <middleend/module/ir_function.h>
#include <vector>

namespace ME
{
    void DeadDefinitionsPass::runOnFunction(Function& function)
    {
        std::unordered_map<Operand*, Instruction*> removable;
        std::unordered_map<Operand*, size_t> useCount;
        const UseVisitor countUse = [&](Operand*& value) {
            if (value->getType() == OperandType::REG) ++useCount[value];
        };
        for (auto& [id, block] : function.blocks)
        {
            for (auto* inst : block->insts)
            {
                auto* definition = visitOperands(*inst, countUse);
                // 调用即使没有结果使用者也可能有副作用，必须保留。
                // 写内存与终结指令没有结果定义。框架的普通 load 没有 volatile 语义。
                if (definition && inst->opcode != Operator::CALL) removable.emplace(definition, inst);
            }
        }

        std::vector<Instruction*> work;
        for (auto& [value, inst] : removable)
            if (useCount[value] == 0) work.push_back(inst);

        InstructionSet removed;
        // 删除一条指令就撤销它对输入的引用。引用数归零时，把对应定义加入工作列表。
        const UseVisitor dropUse = [&](Operand*& value) {
            if (value->getType() != OperandType::REG || --useCount.at(value) != 0) return;
            auto it = removable.find(value);
            if (it != removable.end()) work.push_back(it->second);
        };
        while (!work.empty())
        {
            auto* inst = work.back();
            work.pop_back();
            removed.insert(inst);
            visitOperands(*inst, dropUse);
        }
        eraseInstructions(function, removed);
    }
}  // namespace ME
