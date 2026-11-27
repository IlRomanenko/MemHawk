#include "itest_support.h"
#include "../contract/workloads/exit_call.h"

int main()
{
    itest::Init("itest_exit_call");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    // the shared body calls exit() directly: function-scope destructors do not
    // run there, deinit_memhawk() fires through __attribute__((destructor)),
    // and the run proves that OwnedGuards::Drain() finalizes the TLS
    // callbacks that the threads' exits did not trigger
    return itest::workload::RunExitCall();
}
