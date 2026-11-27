#include "aligned_realloc.h"

#include "itest_support.h"

#include <cstddef>
#include <cstdint>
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
    ICHECK(reinterpret_cast<uintptr_t>(ptr) % Alignment == 0, "aligned_alloc did not honor the requested alignment");

    void* nptr = realloc(ptr, NewSize); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(nptr != nullptr, "realloc returned nullptr");
    // checks the first Size bytes against the pattern
    Blocks().Reallocated(ptr, nptr, NewSize);
    Blocks().Forget(nptr);
    free(nptr); // NOLINT(cppcoreguidelines-no-malloc)

    return 0;
}

} // namespace itest::workload
