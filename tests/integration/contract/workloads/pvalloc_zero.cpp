#include "pvalloc_zero.h"

#include "itest_support.h"

#include <malloc.h>
#include <unistd.h>

namespace itest::workload
{

int RunPvallocZero()
{
    constexpr size_t SmallCount = 64;
    const size_t pageSize = static_cast<size_t>(getpagesize());

    // four page-aligned neighbours of the largest alignment
    void* neighbours[4];
    for (void*& neighbour : neighbours)
    {
        void* ptr = nullptr;
        const int rc = posix_memalign(&ptr, pageSize, pageSize);
        ICHECK(rc == 0, "posix_memalign failed");
        ICHECK(ptr != nullptr, "posix_memalign returned a null block");
        Blocks().Track(ptr, pageSize, pageSize);
        neighbour = ptr;
    }

    // 64 small blocks of 1 to 64 bytes, kept live until the end: this is the
    // state in which jemalloc's pvalloc(0) below is not page-aligned, because
    // its small bins are in use and it serves the call from one of them
    void* small[SmallCount];
    for (size_t i = 0; i < SmallCount; i++)
    {
        void* ptr = malloc(i + 1); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc returned nullptr");
        Blocks().Track(ptr, i + 1);
        small[i] = ptr;
    }

    // the zero-sized pvalloc, registered as the contract workload registers
    // its pvalloc blocks: page-aligned, by its usable size
    void* ptr = pvalloc(0);
    ICHECK(ptr != nullptr, "pvalloc returned nullptr");
    const auto usableSize = malloc_usable_size(ptr);
    // The glibc compatibility target has a nonempty, page-aligned payload.
    ICHECK(usableSize > 0, "pvalloc(0) returned a block with no usable bytes");
    Blocks().Track(ptr, usableSize, pageSize);

    Blocks().CheckAll();

    Blocks().Forget(ptr);
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    for (size_t i = 0; i < SmallCount; i++)
    {
        Blocks().Forget(small[i]);
        free(small[i]); // NOLINT(cppcoreguidelines-no-malloc)
    }
    for (void* neighbour : neighbours)
    {
        Blocks().Forget(neighbour);
        free(neighbour); // NOLINT(cppcoreguidelines-no-malloc)
    }

    ICHECK(Blocks().Count() == 0, "the ledger is not empty at the end");

    return 0;
}

} // namespace itest::workload
