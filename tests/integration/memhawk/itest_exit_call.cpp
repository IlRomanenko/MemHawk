#include "../contract/workloads/exit_call.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_exit_call");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    // the shared body calls exit() directly: function-scope destructors do
    // not run there, and deinit_memhawk() fires through
    // __attribute__((destructor__)) while its detached threads may still be
    // leaving. What the run verifies is that this shutdown neither crashes
    // nor hangs; nothing more specific is asserted.
    return itest::workload::RunExitCall();
}
