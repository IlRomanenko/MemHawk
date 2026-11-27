#include "itest_support.h"

#include <cstdlib>

namespace
{

enum class Result
{
    NotRun,
    AllocationFailed,
    Null,
    NonNull,
};

constinit Result g_result = Result::NotRun;

void CheckBootstrapRealloc()
{
    constexpr size_t kSize = 32;
    auto* volatile allocate = &std::malloc;
    auto* volatile resize = &std::realloc;
    auto* volatile release = &std::free;
    void* ptr = allocate(kSize);
    if (ptr == nullptr)
    {
        g_result = Result::AllocationFailed;
        return;
    }
    g_result = Result::Null;
    void* replacement = resize(ptr, 0); // NOLINT(clang-analyzer-optin.portability.UnixAPI)
    if (replacement != nullptr)
    {
        g_result = Result::NonNull;
        release(replacement);
    }
}

[[gnu::used, gnu::section(".preinit_array")]] void (*const bootstrapCheck)() = CheckBootstrapRealloc;

} // namespace

int main()
{
    itest::Init("itest_bootstrap_realloc_zero");
    itest::CheckMode(itest::Mode::Preload);
    ICHECK(g_result != Result::NotRun, "the bootstrap realloc check did not run");
    ICHECK(g_result != Result::AllocationFailed, "the bootstrap allocation failed");
    ICHECK(g_result == Result::Null, "bootstrap realloc(p, 0) returned a non-null replacement");
    return EXIT_SUCCESS;
}
