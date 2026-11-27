#include "itest_support.h"

#include <cstdlib>

#include "../contract/workloads/alloc_sizes.h"
#include "itest_alloc_sizes_profiler.h"

int main()
{
    itest::Init("itest_alloc_sizes");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));

    // the preinit hook's verdict goes first: when the hook and the shared body
    // both fail, the hook's message is the one printed
    if (itest::workload::ReportBootstrapFailure() != EXIT_SUCCESS)
    {
        return EXIT_FAILURE;
    }
    if (itest::workload::RunAllocSizes() != EXIT_SUCCESS)
    {
        return EXIT_FAILURE;
    }
    return itest::workload::RunAllocSizesProfiler();
}
