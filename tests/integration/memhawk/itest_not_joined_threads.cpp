#include "itest_support.h"
#include "../contract/workloads/not_joined_threads.h"

int main()
{
    itest::Init("itest_not_joined_threads");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunNotJoinedThreads();
}
