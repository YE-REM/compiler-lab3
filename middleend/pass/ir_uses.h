#ifndef __MIDDLEEND_PASS_IR_USES_H__
#define __MIDDLEEND_PASS_IR_USES_H__

#include <middleend/module/ir_instruction.h>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace ME
{
    // Operand*& 引用的是指令中保存指针的那个字段。回调既能读出旧值计数，也能直接换成新值。
    using UseVisitor = std::function<void(Operand*&)>;
    // 键是待替换的旧结果，值是应当使用的操作数。替换关系按函数维护，允许多步传递。
    using ValueReplacements = std::unordered_map<Operand*, Operand*>;
    // 先标记待删除的指令，再由统一遍历释放，避免扫描时改动指令容器。
    using InstructionSet = std::unordered_set<Instruction*>;

    // 遍历可修改的输入操作数。指令有结果时，返回它定义的操作数。
    Operand* visitOperands(Instruction& inst, const UseVisitor& use);
    // 沿无环替换链查到最终保留的值，未登记的操作数原样返回。
    Operand* resolveValue(Operand* value, const ValueReplacements& replacements);
    // 遍历整个函数的使用处，包括跨块使用和 Phi 的回边输入。
    void replaceUses(Function& function, const ValueReplacements& replacements);
    // 只删除指定指令。调用者负责保证结果无人再用，或已记录相应的替换关系。
    void eraseInstructions(Function& function, const InstructionSet& removed);
}

#endif
