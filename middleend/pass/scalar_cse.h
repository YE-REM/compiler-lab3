#ifndef __MIDDLEEND_PASS_SCALAR_CSE_H__
#define __MIDDLEEND_PASS_SCALAR_CSE_H__

#include <middleend/pass.h>

namespace ME
{
    // 标量公共子表达式消除（CSE）。相同计算还须有一份已执行的结果，才能直接复用。
    // 只在函数内沿支配树查找已有定义，不会把分支中的运算提前到分支之前执行。
    class ScalarCSEPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };
}

#endif
