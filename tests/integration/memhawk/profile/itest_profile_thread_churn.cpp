#include "../../contract/workloads/thread_churn.h"
#include "itest_support.h"

#include <cinttypes>
#include <cstddef>
#include <cstdio>

using itest::workload::kChurnAllocations;
using itest::workload::kChurnBlockSize;
using itest::workload::kChurnThreads;

int main()
{
    itest::Init("itest_profile_thread_churn");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));

    ICHECK(itest::workload::RunThreadChurn() == 0, "the thread churn workload failed");
    void* retained = itest::workload::RetainedChurnBlock();
    ICHECK(retained != nullptr, "the thread churn workload left no retained block");

    // Every block of the workload shares one stack, so its trace must count every
    // allocation, and the retained block is the one block still live at exit.
    const auto traceId = itest::HeaderOf(retained).traceId;
    constexpr size_t allocations = kChurnThreads * kChurnAllocations;
    std::printf("THREAD_CHURN %" PRIu32 " %zu %zu 1 %zu %zu\n", traceId, allocations, allocations * kChurnBlockSize,
                kChurnBlockSize, itest::kHeaderOffset);
    // The retained block stays live through the final flush.
    return 0;
}
