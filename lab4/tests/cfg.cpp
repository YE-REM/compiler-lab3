#include <middleend/pass/analysis/cfg.h>
#include <cassert>
#include <iostream>

int main()
{
    // 直接构造中端指令，刻意放入正常程序很难同时触发的多余跳转、失效的 Phi 输入和返回后的调用。
    ME::Function function(new ME::FuncDefInst(ME::DataType::I32, "cfg_test"));
    auto* entry = function.createBlock();
    auto* exit = function.createBlock();
    auto* dead = function.createBlock();

    auto* entryLabel = getLabelOperand(entry->blockId);
    auto* exitLabel = getLabelOperand(exit->blockId);
    auto* deadLabel = getLabelOperand(dead->blockId);
    // 条件的真假目标都是 exit，故入口只应有一条出边。这个化简只依赖目标相同，无须推断条件值。
    entry->insertBack(new ME::BrCondInst(getImmeI32Operand(1), exitLabel, exitLabel));
    // 第一条跳转已终结入口块，后面的跳转不会执行。dead 虽然能去 exit，从入口却到不了 dead。
    entry->insertBack(new ME::BrUncondInst(deadLabel));
    dead->insertBack(new ME::BrUncondInst(exitLabel));

    // 先按两个前驱填写不同的值。删掉 dead 后须连同它带来的 99 一起移除，保留入口带来的 7。
    auto* phi = new ME::PhiInst(ME::DataType::I32, getRegOperand(function.getNewRegId()));
    phi->addIncoming(getImmeI32Operand(7), entryLabel);
    phi->addIncoming(getImmeI32Operand(99), deadLabel);
    exit->insertBack(phi);
    exit->insertBack(new ME::RetInst(ME::DataType::I32, phi->res));
    // 可达的调用通常要保留。这里的调用在 ret 之后，控制流永远走不到它。
    exit->insertBack(new ME::CallInst(ME::DataType::VOID, "putint"));

    // 第一次请求构图并清理函数，第二次应直接命中同一份缓存。
    auto* cfg = ME::Analysis::AM.get<ME::Analysis::CFG>(function);
    assert(ME::Analysis::AM.get<ME::Analysis::CFG>(function) == cfg);
    // 编号按创建顺序分配。只留下 0 → 1，正向与反向邻接表都不能含重复边或已删除的块 2。
    assert(function.getBlock(2) == nullptr);
    assert(cfg->id2block.size() == 2);
    assert((cfg->G_id[0] == std::vector<size_t>{1}));
    assert((cfg->invG_id[1] == std::vector<size_t>{0}));
    // 同时核对实际指令和 Phi 的来源，防止只改了图却留下与图不一致的 IR。
    assert(entry->insts.size() == 1 && entry->insts.front()->opcode == ME::Operator::BR_UNCOND);
    assert(exit->insts.size() == 2 && exit->insts.back()->opcode == ME::Operator::RET);
    assert(phi->incomingVals.size() == 1 && phi->incomingVals.at(entryLabel) == getImmeI32Operand(7));
    // 使缓存失效，再从清理过的函数重建。入口仍应恰有一条边，旧 cfg 指针此时不能再解引用。
    ME::Analysis::AM.invalidate(function);
    assert(ME::Analysis::AM.get<ME::Analysis::CFG>(function)->G_id[0].size() == 1);
    ME::Analysis::AM.invalidate(function);
    std::cout << "CFG: unreachable block, trailing instructions, duplicate edge, stale phi input, cache rebuild passed\n";
}
