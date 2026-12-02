#include "../contract/workloads/not_joined_threads.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_not_joined_threads");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunNotJoinedThreads();
}
