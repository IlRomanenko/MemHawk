#include "itest_support.h"
#include "../contract/workloads/fork_process.h"

int main()
{
    itest::Init("itest_fork_process");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunForkProcess();
}
