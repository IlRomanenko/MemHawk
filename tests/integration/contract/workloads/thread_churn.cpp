// Threads that come and go under a tight descriptor budget.
//
// An allocator or a profiler that keeps one descriptor per thread, for the
// threads that have exited, runs the process into its descriptor limit: from
// then on no file can be opened, and an unwinder that needs its descriptor
// cannot read a stack, so allocations lose their trace. The workload lowers
// the soft descriptor limit before the first thread exists, creates and joins
// kChurnThreads threads one after the other, and counts the open descriptors
// once the last one is gone.

#include "thread_churn.h"

#include "itest_support.h"

#include <sys/resource.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fcntl.h>
#include <thread>

namespace itest::workload
{
namespace
{

// The soft limit of the run. The churned threads share it with whatever the
// process had open before: two descriptors per thread, as one libunwind
// release left behind, reach it after about thirty threads.
constexpr rlim_t kDescriptorLimit = 64;
// What the churn may leave open beyond the descriptors the process already
// had: the threads of the workload need none.
constexpr size_t kDescriptorSlack = 4; // actual value should be zero

void* volatile g_retained = nullptr;

// Lowers the soft descriptor limit and returns the limit in effect. A limit
// that is lower already stays: neither limit is ever raised.
rlim_t LimitDescriptors()
{
    rlimit limit{};
    ICHECK(getrlimit(RLIMIT_NOFILE, &limit) == 0, "could not read the descriptor limit");
    limit.rlim_cur = std::min({kDescriptorLimit, limit.rlim_cur, limit.rlim_max});
    ICHECK(setrlimit(RLIMIT_NOFILE, &limit) == 0, "could not lower the descriptor limit");
    return limit.rlim_cur;
}

// No descriptor is opened at a number at or above the soft limit, so asking
// about each number below it counts everything the run could have added and
// needs no descriptor of its own.
size_t OpenDescriptors(rlim_t softLimit)
{
    size_t count = 0;
    for (rlim_t number = 0; number < softLimit; number++)
    {
        if (fcntl(static_cast<int>(number), F_GETFD) != -1)
        {
            ++count;
        }
    }
    return count;
}

// Allocates kChurnAllocations blocks at this one call site and frees them all,
// except the first block of the first thread: it stays live for the rest of
// the run.
void Churn(size_t index)
{
    auto* volatile allocate = &std::malloc;
    auto* volatile release = &std::free;
    std::array<void*, kChurnAllocations> blocks{};
    for (void*& block : blocks)
    {
        block = allocate(kChurnBlockSize);
        ICHECK(block != nullptr, "malloc for a churn block returned nullptr");
    }
    size_t released = 0;
    if (index == 0)
    {
        g_retained = blocks.front();
        released = 1;
    }
    for (size_t i = released; i < blocks.size(); i++)
    {
        release(blocks[i]);
    }
}

} // namespace

int RunThreadChurn()
{
    const rlim_t softLimit = LimitDescriptors();
    const size_t openBefore = OpenDescriptors(softLimit);
    // The count can grow only up to the limit. With little room left, even a
    // descriptor per thread stays within the allowance and the final check
    // would say nothing, so a run without room fails here instead.
    if (softLimit - openBefore < kDescriptorLimit / 2)
    {
        itest::FailFormatted(__FILE__, __LINE__,
                             "%zu of the %zu descriptors the limit allows are taken before the first thread",
                             openBefore, softLimit);
    }

    for (size_t index = 0; index < kChurnThreads; index++)
    {
        std::thread thread(Churn, index);
        thread.join();
    }

    ICHECK(g_retained != nullptr, "the first thread left no retained block");
    itest::Blocks().Track(g_retained, kChurnBlockSize);
    itest::Blocks().CheckAll();

    const size_t openAfter = OpenDescriptors(softLimit);
    if (openAfter > openBefore + kDescriptorSlack)
    {
        itest::FailFormatted(
            __FILE__, __LINE__,
            "%zu descriptors are open after %zu threads came and went, %zu before and at most %zu more", openAfter,
            kChurnThreads, openBefore, kDescriptorSlack);
    }
    return 0;
}

void* RetainedChurnBlock()
{
    return g_retained;
}

} // namespace itest::workload
