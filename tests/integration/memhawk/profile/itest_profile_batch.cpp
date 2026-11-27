#include "itest_support.h"

#include <array>
#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <limits>

int main()
{
    itest::Init("itest_profile_batch");
    itest::CheckMode(itest::Mode::Preload);

    constexpr std::array<size_t, 4> sizes{19, 257, 4099, 8197};
    std::array<void*, sizes.size()> blocks{};
    auto* volatile mallocFn = &std::malloc;
    auto* volatile callocFn = &std::calloc;
    auto* volatile reallocFn = &std::realloc;
    auto* volatile freeFn = &std::free;
    // Pass the same actual call site in each iteration even in an optimized build.
#pragma GCC unroll 1
    for (size_t i = 0; i < sizes.size(); ++i)
    {
        blocks[i] = mallocFn(sizes[i]);
        ICHECK(blocks[i] != nullptr, "batch allocation failed");
        itest::Blocks().Track(blocks[i], sizes[i]);
    }
    itest::Blocks().CheckAll();
    const auto batchId = itest::HeaderOf(blocks.front()).traceId;
    for (void* block : blocks)
    {
        ICHECK(itest::HeaderOf(block).traceId == batchId, "the batch allocations need one shared trace");
    }

    ICHECK(reallocFn(blocks.front(), std::numeric_limits<size_t>::max()) == nullptr,
           "oversized realloc of a batch block succeeded");
    itest::Blocks().Check(blocks.front());
    for (size_t i : {size_t{1}, size_t{2}})
    {
        itest::Blocks().Forget(blocks[i]);
        freeFn(blocks[i]);
    }

    void* aligned = nullptr;
    ICHECK(posix_memalign(&aligned, 256, 513) == 0, "aligned profile allocation failed");
    itest::Blocks().Track(aligned, 513, 256);
    const auto alignedId = itest::HeaderOf(aligned).traceId;

    void* zeroed = callocFn(7, 31);
    ICHECK(zeroed != nullptr, "profile calloc failed");
    itest::Blocks().TrackZeroed(zeroed, 217);
    const auto callocId = itest::HeaderOf(zeroed).traceId;
    itest::Blocks().Forget(zeroed);
    void* zeroSize = reallocFn(zeroed, 0); // NOLINT(clang-analyzer-optin.portability.UnixAPI)
    ICHECK(zeroSize == nullptr, "zero-size realloc did not return null");

    itest::Blocks().CheckAll();
    std::printf("PROFILE_RECORD %" PRIu32 " %" PRIu32 " %" PRIu32 "\n", batchId, alignedId, callocId);
    return EXIT_SUCCESS;
}
