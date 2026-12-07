#ifndef __MIDDLEEND_PASS_SCALAR_CSE_H__
#define __MIDDLEEND_PASS_SCALAR_CSE_H__

#include <middleend/pass.h>

namespace ME
{
    class ScalarCSEPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };
}

#endif
