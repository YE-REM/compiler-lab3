#ifndef __MIDDLEEND_PASS_DEAD_DEFINITIONS_H__
#define __MIDDLEEND_PASS_DEAD_DEFINITIONS_H__

#include <middleend/pass.h>

namespace ME
{
    class DeadDefinitionsPass final : public FunctionPass
    {
      public:
        void runOnFunction(Function& function) override;
    };
}

#endif
