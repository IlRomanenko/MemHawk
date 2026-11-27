#include "alloc_sizes.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <malloc.h>
#include <memory>
#include <unistd.h>

namespace itest::workload
{
namespace
{

using Allocation = std::unique_ptr<unsigned char, decltype(&std::free)>;
constexpr auto MaxSize = std::numeric_limits<std::size_t>::max();

bool CheckAllocationSize()
{
    constexpr std::size_t Count = 7;
    constexpr std::size_t ElementSize = 13;
    constexpr std::size_t Bytes = Count * ElementSize;
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    Allocation data(static_cast<unsigned char*>(std::calloc(Count, ElementSize)), &std::free);
    return data && malloc_usable_size(data.get()) >= Bytes &&
           std::all_of(data.get(), data.get() + Bytes, [](unsigned char byte) { return byte == 0; });
}

bool CheckAlignedSizes()
{
    constexpr std::size_t Alignment = 64;
    // Exercise padding on both sides of the alignment boundary.
    for (std::size_t size : {Alignment - 1, Alignment, Alignment + 1})
    {
        void* ptr = nullptr;
        if (posix_memalign(&ptr, Alignment, size) != 0)
        {
            return false;
        }
        Allocation data(static_cast<unsigned char*>(ptr), &std::free);
        if (!data || reinterpret_cast<std::uintptr_t>(ptr) % Alignment != 0 || malloc_usable_size(ptr) < size)
        {
            return false;
        }
    }
    return true;
}

bool CheckPageRounding()
{
    const auto pageSize = static_cast<std::size_t>(getpagesize());
    for (std::size_t size : {pageSize - 1, pageSize, pageSize + 1})
    {
        const auto expected = size <= pageSize ? pageSize : 2 * pageSize;
        Allocation data(static_cast<unsigned char*>(pvalloc(size)), &std::free);
        if (!data || reinterpret_cast<std::uintptr_t>(data.get()) % pageSize != 0 ||
            malloc_usable_size(data.get()) < expected)
        {
            return false;
        }
    }
    return true;
}

} // namespace

bool PreservesAllocationOnOverflow(void* allocation, std::size_t newSize)
{
    auto* data = static_cast<unsigned char*>(allocation);
    if (!data)
    {
        return false;
    }
    std::fill_n(data, 32, 0xA5);

    auto* volatile reallocFn = &std::realloc;
    errno = 0;
    void* result = reallocFn(data, newSize);
    if (result)
    {
        std::free(result); // NOLINT(cppcoreguidelines-no-malloc)
        return false;
    }
    const bool preserved =
        errno == ENOMEM && std::all_of(data, data + 32, [](unsigned char byte) { return byte == 0xA5; });
    std::free(data); // NOLINT(cppcoreguidelines-no-malloc)
    return preserved;
}

const char* CheckOverflows(bool bootstrap)
{
    constexpr std::size_t Alignment = 64;
    if (!RejectsWithEnomem(&std::malloc, MaxSize))
    {
        return "malloc: metadata addition";
    }
    if (!RejectsWithEnomem(&std::calloc, MaxSize / 2 + 1, std::size_t{2}))
    {
        return "calloc: multiplication";
    }
    if (!RejectsWithEnomem(&std::calloc, MaxSize, std::size_t{1}))
    {
        return "calloc: metadata addition after successful multiplication";
    }
    if (!RejectsWithEnomem(&std::realloc, static_cast<void*>(nullptr), MaxSize))
    {
        return "realloc(nullptr): metadata addition";
    }
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    if (!PreservesAllocationOnOverflow(std::malloc(32), MaxSize))
    {
        return "realloc: metadata addition or original allocation preservation";
    }
    if (!RejectsWithEnomem(&std::aligned_alloc, Alignment, MaxSize - (Alignment - 1)))
    {
        return "aligned_alloc: aligned overhead addition";
    }
    if (!bootstrap &&
        !PreservesAllocationOnOverflow(std::aligned_alloc(Alignment, Alignment), MaxSize - (Alignment - 1)))
    {
        return "realloc: aligned allocation offset addition or original allocation preservation";
    }

    // The status and the untouched output pointer hold for every allocator;
    // whether the call also leaves errno alone is MemHawk's own behaviour, and
    // the memhawk suite asserts it on top of this check.
    unsigned char marker{};
    void* output = &marker;
    auto* volatile posixMemalignFn = &posix_memalign;
    const auto result = posixMemalignFn(&output, Alignment, MaxSize);
    if (result != ENOMEM || output != &marker)
    {
        return "posix_memalign: overflow status or output pointer";
    }

    return nullptr;
}

int RunAllocSizes()
{
    if (const char* failure = CheckOverflows(false))
    {
        std::fprintf(stderr, "Initialized overflow check failed for %s\n", failure);
        return EXIT_FAILURE;
    }
    if (!CheckAllocationSize())
    {
        std::fputs("calloc did not provide the requested zeroed storage\n", stderr);
        return EXIT_FAILURE;
    }
    if (!CheckAlignedSizes())
    {
        std::fputs("posix_memalign did not provide the requested size and alignment\n", stderr);
        return EXIT_FAILURE;
    }
    if (!CheckPageRounding())
    {
        std::fputs("pvalloc did not provide the required page-rounded storage\n", stderr);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

} // namespace itest::workload
