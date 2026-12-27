#ifndef __MIDDLEEND_PASS_MEM2REG_H__
#define __MIDDLEEND_PASS_MEM2REG_H__

#include <middleend/pass.h>

namespace ME
{
    // 先消去单块内可确定来源的标量读写。栈槽可以分配在入口块，实际访问集中在另一个块。
    class LocalMem2RegPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };

    // 跨块提升把不同路径上的赋值整理成 SSA 值，必要时在汇合处插入 Phi。
    // 两个 Pass 都只改写数据流，基本块之间原有的跳转关系保持不变。
    class Mem2RegPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };
}

#endif
