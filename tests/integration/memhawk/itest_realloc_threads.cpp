#include "../contract/workloads/realloc_threads.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_realloc_threads");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunReallocThreads();
}
