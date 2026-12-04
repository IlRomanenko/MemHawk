#include "alloc_contract.h"

#include "itest_support.h"

#include <cerrno>
#include <malloc.h>
#include <unistd.h>

namespace itest::workload
{
namespace
{

// Fixed-size pointer storage: the workload must not hide its own allocations
// inside a container.
template <size_t Capacity>
class PtrList
{
public:
    void Push(void* ptr)
    {
        ICHECK(m_count < Capacity, "the pointer list is full");
        m_data[m_count] = ptr;
        m_count++;
    }

    // by value: the visitors are stateless lambdas, so there is nothing to
    // forward and nothing to move
    template <typename Visitor>
    void ForEach(Visitor visitor)
    {
        for (size_t i = 0; i < m_count; i++)
        {
            visitor(m_data[i]);
        }
    }

private:
    std::array<void*, Capacity> m_data{};
    size_t m_count = 0;
};

void ForgetAndFree(void* ptr)
{
    Blocks().Forget(ptr);
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
}

// The sized frees of the process, whatever provides them.
using FreeSizedFn = void (*)(void*, size_t);
using FreeAlignedSizedFn = void (*)(void*, size_t, size_t);

// Releases one block through each sized free, the ledger verifying the block
// right before the call.
void ReleaseWithSizedFrees(FreeSizedFn freeSized, FreeAlignedSizedFn freeAlignedSized)
{
    constexpr size_t sizedN = 555;
    void* sized = malloc(sizedN); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(sized != nullptr, "malloc for free_sized returned nullptr");
    Blocks().Track(sized, sizedN);
    Blocks().CheckAll();
    Blocks().Forget(sized);
    freeSized(sized, sizedN);

    constexpr size_t alignedN = 555;
    constexpr size_t alignedA = 64;
    void* aligned = aligned_alloc(alignedA, alignedN);
    ICHECK(aligned != nullptr, "aligned_alloc for free_aligned_sized returned nullptr");
    Blocks().Track(aligned, alignedN, alignedA);
    Blocks().CheckAll();
    Blocks().Forget(aligned);
    freeAlignedSized(aligned, alignedA, alignedN);
}

void CheckSizesCase()
{
    constexpr size_t sizes[] = {
        0,
        1,
        7,
        8,
        9,
        15,
        16,
        17,
        23,
        24,
        25,
        1000,
        4095,
        4096,
        4097,
        65535,
        65536,
        65537,
        131071,
        131072,
        131073,
        size_t{1} << 20,
        size_t{16} << 20,
    };
    PtrList<std::size(sizes) + 2> blocks;
    for (const size_t n : sizes)
    {
        // the contract explicitly covers a zero-sized allocation
        void* ptr = malloc(n); // NOLINT(cppcoreguidelines-no-malloc,clang-analyzer-optin.portability.UnixAPI)
        ICHECK(ptr != nullptr, "malloc returned nullptr");
        Blocks().Track(ptr, n);
        blocks.Push(ptr);
    }
    ICHECK(Blocks().Count() > 0, "the ledger is empty after the sizes case");

    // two zero-sized blocks must not collapse into one
    void* zeroA = malloc(0); // NOLINT(cppcoreguidelines-no-malloc)
    void* zeroB = malloc(0); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(zeroA != nullptr, "malloc(0) returned nullptr");
    ICHECK(zeroB != nullptr, "malloc(0) returned nullptr");
    ICHECK(zeroA != zeroB, "malloc(0) returned the same block twice");
    Blocks().Track(zeroA, 0);
    Blocks().Track(zeroB, 0);

    Blocks().CheckAll();
    ForgetAndFree(zeroA);
    ForgetAndFree(zeroB);
    blocks.ForEach([](void* ptr) { ForgetAndFree(ptr); });
    Blocks().CheckAll();
}

void CheckCallocCase()
{
    // keep the oversized request indirect, so the compiler cannot fold it
    auto* volatile callocFn = &calloc;

    errno = 0;
    void* overflowed = callocFn(SIZE_MAX / 2 + 1, 2);
    ICHECK(overflowed == nullptr, "calloc: overflow was not rejected");
    ICHECK(errno == ENOMEM, "calloc: overflow did not set ENOMEM");

    PtrList<4> blocks;
    {
        // This contract deliberately exercises zero-sized allocations.
        void* ptr = callocFn(0, 0); // NOLINT(clang-analyzer-optin.portability.UnixAPI)
        ICHECK(ptr != nullptr, "calloc(0, 0) returned nullptr");
        Blocks().TrackZeroed(ptr, 0);
        blocks.Push(ptr);
    }
    {
        void* ptr = callocFn(0, 8); // NOLINT(clang-analyzer-optin.portability.UnixAPI)
        ICHECK(ptr != nullptr, "calloc(0, 8) returned nullptr");
        Blocks().TrackZeroed(ptr, 0);
        blocks.Push(ptr);
    }
    {
        void* ptr = callocFn(8, 0); // NOLINT(clang-analyzer-optin.portability.UnixAPI)
        ICHECK(ptr != nullptr, "calloc(8, 0) returned nullptr");
        Blocks().TrackZeroed(ptr, 0);
        blocks.Push(ptr);
    }
    {
        constexpr size_t count = 300;
        constexpr size_t element = 37;
        void* ptr = callocFn(count, element);
        ICHECK(ptr != nullptr, "calloc(300, 37) returned nullptr");
        Blocks().TrackZeroed(ptr, count * element);
        blocks.Push(ptr);
    }

    Blocks().CheckAll();
    blocks.ForEach([](void* ptr) { ForgetAndFree(ptr); });
    Blocks().CheckAll();
}

void CheckReallocCase()
{
    void* ptr = malloc(100); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(ptr != nullptr, "malloc(100) returned nullptr");
    Blocks().Track(ptr, 100);

    constexpr size_t chain[] = {50, 100, 5000, 70000, size_t{1} << 20, 300, size_t{1} << 16};
    for (const size_t n : chain)
    {
        const auto old = Blocks().PrepareReallocation(ptr);
        void* moved = realloc(ptr, n); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(moved != nullptr, "realloc along the chain failed");
        Blocks().Reallocated(old, moved, n);
        ptr = moved;
        Blocks().CheckAll();
    }

    // an oversized request must fail with ENOMEM and keep the original intact
    auto* volatile reallocFn = &realloc;
    errno = 0;
    void* overflowed = reallocFn(ptr, Huge());
    ICHECK(overflowed == nullptr, "realloc(SIZE_MAX - 8) was not rejected");
    ICHECK(errno == ENOMEM, "realloc(SIZE_MAX - 8) did not set ENOMEM");
    Blocks().Check(ptr);

    void* fresh = realloc(nullptr, 64); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(fresh != nullptr, "realloc(nullptr, 64) returned nullptr");
    Blocks().Track(fresh, 64);

    // zero size frees the block; a returned block must not alias a live one
    Blocks().Forget(ptr);
    errno = 0;
    void* zeroed = reallocFn(ptr, 0);
    if (zeroed != nullptr)
    {
        ICHECK(!Blocks().Tracks(zeroed), "realloc(p, 0) returned a live block");
        free(zeroed); // NOLINT(cppcoreguidelines-no-malloc)
    }

    Blocks().CheckAll();
    ForgetAndFree(fresh);
    Blocks().CheckAll();
}

void CheckMiscCase()
{
    constexpr size_t n = 666;
    void* ptr = malloc(n); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(ptr != nullptr, "malloc returned nullptr");
    Blocks().Track(ptr, n);

    ICHECK(malloc_usable_size(nullptr) == 0, "malloc_usable_size(nullptr) is not 0");
    ICHECK(malloc_usable_size(ptr) >= Blocks().Size(ptr), "the usable size is smaller than the requested size");

    free(nullptr); // NOLINT(cppcoreguidelines-no-malloc)

    Blocks().CheckAll();
    Blocks().Forget(ptr);
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    ptr = nullptr;

    // Resolve sized frees at runtime so we can exercise the preload exports
    // even when building against glibc headers older than 2.43.
    const auto freeSized = reinterpret_cast<FreeSizedFn>(dlsym(RTLD_DEFAULT, "free_sized"));
    const auto freeAlignedSized = reinterpret_cast<FreeAlignedSizedFn>(dlsym(RTLD_DEFAULT, "free_aligned_sized"));
    if (freeSized == nullptr || freeAlignedSized == nullptr)
    {
        ICHECK(!ITEST_REQUIRE_SIZED_FREE, "free_sized and free_aligned_sized are not provided in this process");
    }
    else
    {
        ReleaseWithSizedFrees(freeSized, freeAlignedSized);
    }

#ifdef __GLIBC_PREREQ
#if __GLIBC_PREREQ(2, 26)
    constexpr size_t element = 40;
    void* arrayPtr = malloc(element); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(arrayPtr != nullptr, "malloc for reallocarray returned nullptr");
    Blocks().Track(arrayPtr, element);
    const auto old = Blocks().PrepareReallocation(arrayPtr);
    void* grown = reallocarray(arrayPtr, 4, element);
    ICHECK(grown != nullptr, "reallocarray(4, 40) returned nullptr");
    Blocks().Reallocated(old, grown, 4 * element);
    Blocks().CheckAll();
    ForgetAndFree(grown);
#endif
#endif

    Blocks().CheckAll();
}

void CheckAlignedCase()
{
    PtrList<96> blocks;

    constexpr size_t alignments[] = {1, 2, 4, 8, 16, 32, 64, 256, 4096, 65536};
    constexpr size_t sizes[] = {0, 1, 17, 100, 70000};
    for (const size_t a : alignments)
    {
        for (const size_t n : sizes)
        {
            void* ptr = aligned_alloc(a, n);
            ICHECK(ptr != nullptr, "aligned_alloc returned nullptr");
            Blocks().Track(ptr, n, a);
            blocks.Push(ptr);
        }
    }

    constexpr size_t memalignAlignments[] = {sizeof(void*), 16, 64, 4096, 65536};
    for (const size_t a : memalignAlignments)
    {
        void* ptr = nullptr;
        const int rc = posix_memalign(&ptr, a, 333);
        ICHECK(rc == 0, "posix_memalign failed");
        ICHECK(ptr != nullptr, "posix_memalign returned a null block");
        Blocks().Track(ptr, 333, a);
        blocks.Push(ptr);
    }

    const size_t pageSize = static_cast<size_t>(getpagesize());
    // pvalloc(0) is the workload pvalloc_zero
    constexpr size_t pvallocSizes[] = {1, 4095, 4096, 4097, 70000};
    for (const size_t n : pvallocSizes)
    {
        void* ptr = pvalloc(n);
        ICHECK(ptr != nullptr, "pvalloc returned nullptr");
        Blocks().Track(ptr, malloc_usable_size(ptr), pageSize);
        blocks.Push(ptr);
    }

    constexpr size_t vallocSizes[] = {1, 4097, 70000};
    for (const size_t n : vallocSizes)
    {
        void* ptr = valloc(n);
        ICHECK(ptr != nullptr, "valloc returned nullptr");
        Blocks().Track(ptr, n, pageSize);
        blocks.Push(ptr);
    }

    {
        void* ptr = memalign(4096, 100);
        ICHECK(ptr != nullptr, "memalign(4096, 100) returned nullptr");
        Blocks().Track(ptr, 100, 4096);
        blocks.Push(ptr);
    }

    Blocks().CheckAll();
    blocks.ForEach([](void* ptr) { ForgetAndFree(ptr); });
    Blocks().CheckAll();
}

void CheckRejectionsCase()
{
    // keep the invalid requests indirect, so the compiler cannot fold them
    auto* volatile alignedAllocFn = &aligned_alloc;

    errno = 0;
    void* ptr = alignedAllocFn(0, 32);
    ICHECK(ptr == nullptr, "aligned_alloc(0, 32) was not rejected");
    ICHECK(errno == EINVAL, "aligned_alloc(0, 32) did not set EINVAL");
    errno = 0;
    ptr = alignedAllocFn(24, 32);
    ICHECK(ptr == nullptr, "aligned_alloc(24, 32) was not rejected");
    ICHECK(errno == EINVAL, "aligned_alloc(24, 32) did not set EINVAL");

    auto* volatile posixMemalignFn = &posix_memalign;
    constexpr size_t alignments[] = {0, 24, 3};
    for (const size_t alignment : alignments)
    {
        errno = EDOM;
        int marker = 0;
        void* const sentinel = &marker;
        void* out = sentinel;
        const int rc = posixMemalignFn(&out, alignment, 32);
        ICHECK(rc == EINVAL, "posix_memalign with an invalid alignment was not rejected with EINVAL");
        ICHECK(out == sentinel, "posix_memalign with an invalid alignment overwrote the output");
        ICHECK(errno == EDOM, "posix_memalign with an invalid alignment changed errno");
    }

    Blocks().CheckAll();
}

} // namespace

int RunAllocContract()
{
    CheckSizesCase();
    CheckCallocCase();
    CheckReallocCase();
    CheckMiscCase();
    CheckAlignedCase();
    CheckRejectionsCase();

    ICHECK(Blocks().Count() == 0, "the ledger is not empty at the end");
    return 0;
}

} // namespace itest::workload
