#include "../contract/workloads/dlopen_threads.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_dlopen_threads");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunDlopenThreads();
}
