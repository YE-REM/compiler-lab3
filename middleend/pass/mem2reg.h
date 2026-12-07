#ifndef __MIDDLEEND_PASS_MEM2REG_H__
#define __MIDDLEEND_PASS_MEM2REG_H__

#include <middleend/pass.h>

namespace ME
{
    class LocalMem2RegPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };

    class Mem2RegPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };
}

#endif
