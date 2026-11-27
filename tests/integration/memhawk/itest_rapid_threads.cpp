#include "itest_support.h"
#include "../contract/workloads/rapid_threads.h"

int main()
{
    itest::Init("itest_rapid_threads");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunRapidThreads();
}
