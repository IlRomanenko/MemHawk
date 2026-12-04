#include "aligned_realloc.h"

#include "itest_support.h"

#include <cstddef>
#include <cstdlib>

namespace itest::workload
{

int RunAlignedRealloc()
{
    constexpr size_t Size = 728;
    constexpr size_t Alignment = 1024;
    constexpr size_t NewSize = Size + 19;

    void* ptr = aligned_alloc(Alignment, Size);
    ICHECK(ptr != nullptr, "aligned_alloc returned nullptr");
    Blocks().Track(ptr, Size, Alignment);
    // The ledger checks the alignment, with the pointer read back from its own
    // table. A `ptr % Alignment` written out here is deleted by the optimizer:
    // it takes the alignment argument of aligned_alloc as a promise about the
    // result (the call is emitted `align 1024`) and removes a check that
    // questions it.
    Blocks().Check(ptr); // pattern and the requested alignment, before the realloc

    const auto old = Blocks().PrepareReallocation(ptr);
    void* nptr = realloc(ptr, NewSize); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(nptr != nullptr, "realloc returned nullptr");
    // checks the first Size bytes against the pattern
    Blocks().Reallocated(old, nptr, NewSize);
    Blocks().Forget(nptr);
    free(nptr); // NOLINT(cppcoreguidelines-no-malloc)

    return 0;
}

} // namespace itest::workload
