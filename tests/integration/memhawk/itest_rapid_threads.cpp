#include "../contract/workloads/rapid_threads.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_rapid_threads");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunRapidThreads();
}
