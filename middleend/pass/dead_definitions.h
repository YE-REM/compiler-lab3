#ifndef __MIDDLEEND_PASS_DEAD_DEFINITIONS_H__
#define __MIDDLEEND_PASS_DEAD_DEFINITIONS_H__

#include <middleend/pass.h>

namespace ME
{
    // 按 SSA 结果的引用次数递归清除无用定义。可达性由 CFG 处理，这里只沿值的依赖关系追溯。
    // 循环中的 Phi 和更新指令若只相互引用，计数仍非零，这个 Pass 不负责消除这类环。
    class DeadDefinitionsPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };
}

#endif
