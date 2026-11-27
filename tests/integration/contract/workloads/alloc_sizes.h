#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdlib>

namespace itest::workload
{

template <typename Function, typename... Args>
bool RejectsWithEnomem(Function function, Args... args)
{
    // Keep the call indirect so the compiler cannot fold an oversized request.
    Function volatile call = function;
    errno = 0;
    void* result = call(args...);
    const bool rejected = result == nullptr && errno == ENOMEM;
    std::free(result); // NOLINT(cppcoreguidelines-no-malloc)
    return rejected;
}

bool PreservesAllocationOnOverflow(void* allocation, size_t newSize);
// The overflow checks that hold for every allocator. nullptr when all pass, else the failed check's name.
// bootstrap: the check runs before main, from an ELF preinit hook.
const char* CheckOverflows(bool bootstrap);
int RunAllocSizes();

} // namespace itest::workload
