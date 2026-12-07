#ifndef __MIDDLEEND_PASS_IR_USES_H__
#define __MIDDLEEND_PASS_IR_USES_H__

#include <middleend/module/ir_instruction.h>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace ME
{
    using UseVisitor = std::function<void(Operand*&)>;
    using ValueReplacements = std::unordered_map<Operand*, Operand*>;
    using InstructionSet = std::unordered_set<Instruction*>;

    // 遍历可修改的输入操作数。指令有结果时，返回它定义的操作数。
    Operand* visitOperands(Instruction& inst, const UseVisitor& use);
    Operand* resolveValue(Operand* value, const ValueReplacements& replacements);
    void replaceUses(Function& function, const ValueReplacements& replacements);
    void eraseInstructions(Function& function, const InstructionSet& removed);
}

#endif
