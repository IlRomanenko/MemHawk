#include "itest_alloc_sizes_profiler.h"

#include "../contract/workloads/alloc_sizes.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <malloc.h>
#include <unistd.h>

namespace itest::workload
{
namespace
{

constexpr auto MaxSize = std::numeric_limits<std::size_t>::max();

constinit const char* bootstrapFailure = "the ELF preinit hook did not run";
constinit void* bootstrapAllocation = nullptr;

// The overflow checks that hold for glibc and MemHawk and for none of the
// other allocators measured (jemalloc and heaptrack), in the order the one
// test used to make them: the page-rounded family's rejections of glibc, the
// full posix_memalign check whose errno part is MemHawk's own, and the two
// rejections caused by the width of the profiler's offset field.
const char* CheckMemhawkOverflows(bool bootstrap)
{
    constexpr std::size_t Alignment = 64;
    const auto pageSize = static_cast<std::size_t>(getpagesize());
    if (!RejectsWithEnomem(&valloc, MaxSize))
    {
        return "valloc: metadata addition";
    }
    if (bootstrap && !RejectsWithEnomem(&valloc, MaxSize - pageSize))
    {
        return "valloc: bootstrap alignment padding addition";
    }
    if (!RejectsWithEnomem(&pvalloc, MaxSize))
    {
        return "pvalloc: page rounding";
    }
    if (!RejectsWithEnomem(&pvalloc, MaxSize - (pageSize - 1)))
    {
        return "pvalloc: overhead addition after successful rounding";
    }

    unsigned char marker{};
    void* output = &marker;
    auto* volatile posixMemalignFn = &posix_memalign;
    errno = EDOM;
    const auto result = posixMemalignFn(&output, Alignment, MaxSize);
    if (result != ENOMEM || output != &marker || errno != EDOM)
    {
        return "posix_memalign: overflow status, output pointer or errno";
    }

    constexpr auto TooLargeAlignment = std::uint64_t{1} << 32;
    if constexpr (TooLargeAlignment <= MaxSize)
    {
        constexpr auto alignment = static_cast<std::size_t>(TooLargeAlignment);
        if (!RejectsWithEnomem(&std::aligned_alloc, alignment, std::size_t{0}))
        {
            return "aligned_alloc: alignment exceeds the metadata offset range";
        }
        errno = EDOM;
        const auto alignmentResult = posixMemalignFn(&output, alignment, 1);
        if (alignmentResult != ENOMEM || output != &marker || errno != EDOM)
        {
            return "posix_memalign: alignment exceeds the metadata offset range";
        }
    }
    return nullptr;
}

void CheckBootstrapOverflows()
{
    bootstrapFailure = CheckOverflows(true);
    if (bootstrapFailure == nullptr)
    {
        bootstrapFailure = CheckMemhawkOverflows(true);
    }
    bootstrapAllocation = std::malloc(32); // NOLINT(cppcoreguidelines-no-malloc)
}

// The executable's ELF preinit array runs before the preloaded library's constructor.
[[gnu::used, gnu::section(".preinit_array")]] void (*const bootstrapCheck)() = CheckBootstrapOverflows;

} // namespace

int ReportBootstrapFailure()
{
    if (bootstrapFailure)
    {
        std::fprintf(stderr, "Bootstrap overflow check failed for %s\n", bootstrapFailure);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int RunAllocSizesProfiler()
{
    if (const char* failure = CheckMemhawkOverflows(false))
    {
        std::fprintf(stderr, "Initialized overflow check failed for %s\n", failure);
        return EXIT_FAILURE;
    }
    if (!PreservesAllocationOnOverflow(bootstrapAllocation, MaxSize))
    {
        std::fputs("Overflowing realloc failed to preserve a bootstrap allocation after initialization\n", stderr);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

} // namespace itest::workload
