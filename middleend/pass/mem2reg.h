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
}

#endif
