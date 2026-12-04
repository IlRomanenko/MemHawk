#include "itest_support.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <thread>

int main()
{
    itest::Init("itest_profile_record");
    itest::CheckMode(itest::Mode::Preload);

    constexpr size_t miB = size_t{1024} * 1024;
    auto* volatile mallocFn = &std::malloc;
    auto* volatile reallocFn = &std::realloc;

    void* retained = mallocFn(miB);
    void* handedOff = mallocFn(2 * miB);
    void* original = mallocFn(3 * miB);
    ICHECK(retained != nullptr, "cannot allocate the retained block");
    ICHECK(handedOff != nullptr, "cannot allocate the cross-thread block");
    ICHECK(original != nullptr, "cannot allocate the realloc block");
    itest::Blocks().Track(retained, miB);
    itest::Blocks().Track(handedOff, 2 * miB);
    itest::Blocks().Track(original, 3 * miB);
    itest::Blocks().CheckAll();

    const auto retainedId = itest::HeaderOf(retained).traceId;
    const auto handedOffId = itest::HeaderOf(handedOff).traceId;
    const auto originalId = itest::HeaderOf(original).traceId;

    std::thread consumer([handedOff] {
        itest::Blocks().Forget(handedOff);
        std::free(handedOff); // NOLINT(cppcoreguidelines-no-malloc)
    });
    consumer.join();

    const auto old = itest::Blocks().PrepareReallocation(original);
    void* grown = reallocFn(original, 4 * miB);
    ICHECK(grown != nullptr, "cannot grow the profile block");
    itest::Blocks().Reallocated(old, grown, 4 * miB);
    itest::Blocks().CheckAll();
    const auto grownId = itest::HeaderOf(grown).traceId;

    std::printf("PROFILE_RECORD %u %u %u %u\n", retainedId, handedOffId, originalId, grownId);
    // Keep the retained and grown blocks live through the final flush.
    return EXIT_SUCCESS;
}
