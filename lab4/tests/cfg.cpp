#include <middleend/pass/analysis/cfg.h>
#include <cassert>
#include <iostream>

int main()
{
    ME::Function function(new ME::FuncDefInst(ME::DataType::I32, "cfg_test"));
    auto* entry = function.createBlock();
    auto* exit = function.createBlock();
    auto* dead = function.createBlock();

    auto* entryLabel = getLabelOperand(entry->blockId);
    auto* exitLabel = getLabelOperand(exit->blockId);
    auto* deadLabel = getLabelOperand(dead->blockId);
    entry->insertBack(new ME::BrCondInst(getImmeI32Operand(1), exitLabel, exitLabel));
    entry->insertBack(new ME::BrUncondInst(deadLabel));
    dead->insertBack(new ME::BrUncondInst(exitLabel));

    auto* phi = new ME::PhiInst(ME::DataType::I32, getRegOperand(function.getNewRegId()));
    phi->addIncoming(getImmeI32Operand(7), entryLabel);
    phi->addIncoming(getImmeI32Operand(99), deadLabel);
    exit->insertBack(phi);
    exit->insertBack(new ME::RetInst(ME::DataType::I32, phi->res));
    exit->insertBack(new ME::CallInst(ME::DataType::VOID, "putint"));

    auto* cfg = ME::Analysis::AM.get<ME::Analysis::CFG>(function);
    assert(ME::Analysis::AM.get<ME::Analysis::CFG>(function) == cfg);
    assert(function.getBlock(2) == nullptr);
    assert(cfg->id2block.size() == 2);
    assert((cfg->G_id[0] == std::vector<size_t>{1}));
    assert((cfg->invG_id[1] == std::vector<size_t>{0}));
    assert(entry->insts.size() == 1 && entry->insts.front()->opcode == ME::Operator::BR_UNCOND);
    assert(exit->insts.size() == 2 && exit->insts.back()->opcode == ME::Operator::RET);
    assert(phi->incomingVals.size() == 1 && phi->incomingVals.at(entryLabel) == getImmeI32Operand(7));
    ME::Analysis::AM.invalidate(function);
    assert(ME::Analysis::AM.get<ME::Analysis::CFG>(function)->G_id[0].size() == 1);
    ME::Analysis::AM.invalidate(function);
    std::cout << "CFG: unreachable block, trailing instructions, duplicate edge, stale phi input, cache rebuild passed\n";
}
