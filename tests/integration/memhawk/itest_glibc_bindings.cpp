#include "itest_support.h"

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <malloc.h>

namespace
{

const char* ObjectName(const Dl_info& object)
{
    if (object.dli_fname == nullptr)
    {
        return "<unknown>";
    }
    const char* slash = std::strrchr(object.dli_fname, '/');
    return slash ? slash + 1 : object.dli_fname;
}

void CheckProvider(const char* symbol, const void* address, const Dl_info& expected)
{
    if (address == nullptr)
    {
        itest::FailFormatted(__FILE__, __LINE__, "%s is missing from the dynamic symbol scope", symbol);
    }

    Dl_info actual{};
    if (dladdr(address, &actual) == 0 || actual.dli_fbase != expected.dli_fbase)
    {
        itest::FailFormatted(__FILE__, __LINE__, "%s resolved outside the malloc provider: expected %s, got %s", symbol,
                             ObjectName(expected), ObjectName(actual));
    }
}

void CheckPublicBindings(const Dl_info& provider)
{
    struct Binding
    {
        const char* name;
        const void* address;
    };

    const Binding bindings[] = {
        {"malloc", reinterpret_cast<const void*>(&std::malloc)},
        {"calloc", reinterpret_cast<const void*>(&std::calloc)},
        {"realloc", reinterpret_cast<const void*>(&std::realloc)},
        {"free", reinterpret_cast<const void*>(&std::free)},
        {"aligned_alloc", reinterpret_cast<const void*>(&std::aligned_alloc)},
        {"posix_memalign", reinterpret_cast<const void*>(&posix_memalign)},
        {"memalign", reinterpret_cast<const void*>(&memalign)},
        {"valloc", reinterpret_cast<const void*>(&valloc)},
        {"pvalloc", reinterpret_cast<const void*>(&pvalloc)},
        {"malloc_usable_size", reinterpret_cast<const void*>(&malloc_usable_size)},
        {"dlopen", reinterpret_cast<const void*>(&dlopen)},
        {"dlclose", reinterpret_cast<const void*>(&dlclose)},
    };
    for (const Binding& binding : bindings)
    {
        CheckProvider(binding.name, binding.address, provider);
    }
}

void* ResolveBinding(const char* name, const Dl_info& provider)
{
    void* address = dlsym(RTLD_DEFAULT, name);
    CheckProvider(name, address, provider);
    return address;
}

void CheckCompatibilityBindings(const Dl_info& provider)
{
    // These entry points are exported by MemHawk. A glibc header may omit
    // their declarations, so look them up in the running process.
    constexpr const char* names[] = {
        "__libc_malloc", "__libc_free",      "__libc_realloc", "__libc_calloc", "__libc_memalign",
        "__libc_valloc", "__posix_memalign", "cfree",          "free_sized",    "free_aligned_sized",
    };
    for (const char* name : names)
    {
        ResolveBinding(name, provider);
    }
}

void CheckMixedAllocation(const Dl_info& provider)
{
    const auto callocAlias = reinterpret_cast<decltype(&std::calloc)>(ResolveBinding("__libc_calloc", provider));
    const auto freeAlias = reinterpret_cast<decltype(&std::free)>(ResolveBinding("__libc_free", provider));
    auto* volatile reallocFn = &std::realloc;

    // The public realloc and the compatibility aliases must agree on the
    // block layout and ownership, even when tracking is disabled.
    constexpr size_t initialSize = 73;
    constexpr size_t grownSize = 293;
    void* block = callocAlias(initialSize, 1);
    ICHECK(block != nullptr, "__libc_calloc returned nullptr");
    itest::Blocks().TrackZeroed(block, initialSize);
    itest::Blocks().Check(block);

    const auto old = itest::Blocks().PrepareReallocation(block);
    void* grown = reallocFn(block, grownSize);
    ICHECK(grown != nullptr, "realloc of a __libc_calloc block failed");
    itest::Blocks().Reallocated(old, grown, grownSize);
    itest::Blocks().Forget(grown);
    freeAlias(grown);
}

void CheckZeroReallocation()
{
    auto* volatile mallocFn = &std::malloc;
    auto* volatile reallocFn = &std::realloc;
    void* block = mallocFn(61);
    ICHECK(block != nullptr, "malloc before zero-size realloc failed");
    itest::Blocks().Track(block, 61);
    itest::Blocks().Forget(block);
    // MemHawk defines the zero-size behavior exercised by this test.
    void* result = reallocFn(block, 0); // NOLINT(clang-analyzer-optin.portability.UnixAPI)
    ICHECK(result == nullptr, "MemHawk realloc(p, 0) returned a non-null pointer");
}

} // namespace

int main(int argc, char** argv)
{
    itest::Init("itest_glibc_bindings");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));

    Dl_info provider{};
    ICHECK(dladdr(reinterpret_cast<const void*>(&std::malloc), &provider) != 0, "cannot identify the malloc provider");

    if (argc == 2 && std::strcmp(argv[1], "wrong-provider") == 0)
    {
        // Calibrate the per-symbol check with a real glibc address while the
        // process itself is correctly preloaded with MemHawk.
        const auto ordinaryCalloc = itest::ResolveOrdinary<decltype(&std::calloc)>("calloc");
        CheckProvider("calloc", reinterpret_cast<const void*>(ordinaryCalloc), provider);
        return 0;
    }

    ICHECK(argc == 1, "unexpected command-line arguments");
    CheckPublicBindings(provider);
    CheckCompatibilityBindings(provider);
    CheckMixedAllocation(provider);
    CheckZeroReallocation();
    return EXIT_SUCCESS;
}
