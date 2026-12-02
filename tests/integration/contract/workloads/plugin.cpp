// The plugin of the dlopen/dlsym workload (dlopen.cpp).
//
// dlopen(RTLD_NOW) loads the module and runs its constructor inside the
// loader: the constructor allocates three canary blocks through the process
// allocator (which the profiler replaces under LD_PRELOAD) and fills them
// with patterns, and the test re-checks them through itest_plugin_canaries_ok()
// until just before the close. itest_plugin_alloc/free hand out and release
// blocks of the module's own, and itest_plugin_tls_bump touches the module's
// __thread variable, whose tls_model("global-dynamic") overrides the project's
// -ftls-model=initial-exec, so loading the module exercises the loader's
// dynamic TLS allocation. The destructor runs inside the loader at the last
// dlclose: it re-checks the three canary blocks with the module's own pattern
// check, frees them, allocates and frees two more blocks through the process
// allocator, and leaves one line in the file ITEST_PLUGIN_MARKER names, which
// the workload reads after the close.
//
// The module is self-contained: it cannot use itest_support.h, so it carries
// its own pattern fill and check, and it reports its own mistakes by aborting
// with a message on stderr.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string_view>
#include <unistd.h>

// The project compiles everything with -fvisibility=hidden; these definitions
// must stay visible for dlsym(), and 'used' keeps them alive under LTO.
#define PLUGIN_EXPORT __attribute__((visibility("default"), used))

namespace
{

constexpr size_t kCanaryCount = 3;
constexpr size_t kCanarySizes[kCanaryCount] = {31, 129, 4099};

uint64_t Mix64(uint64_t value)
{
    value ^= value >> 30;
    value *= 0x94D049BB133111EBULL;
    value ^= value >> 27;
    value *= 0xBF58476D1CE4E5B9ULL;
    value ^= value >> 31;
    return value;
}

// The seed of a block: a pure function of its address.
uint64_t SeedOf(const void* ptr)
{
    return Mix64(reinterpret_cast<uintptr_t>(ptr) ^ 0xA24BAED4963EE407ULL);
}

uint64_t PatternWord(uint64_t seed, uint64_t wordIndex)
{
    return Mix64(seed + wordIndex * 0x9E3779B97F4A7C15ULL);
}

uint8_t PatternByte(uint64_t seed, size_t index)
{
    const auto shift = static_cast<uint64_t>((index % sizeof(uint64_t)) * 8U);
    return static_cast<uint8_t>(PatternWord(seed, index / sizeof(uint64_t)) >> shift);
}

void FillPattern(uint8_t* data, size_t size, uint64_t seed)
{
    for (size_t i = 0; i < size; i++)
    {
        data[i] = PatternByte(seed, i);
    }
}

bool PatternMatches(const uint8_t* data, size_t size, uint64_t seed)
{
    for (size_t i = 0; i < size; i++)
    {
        if (data[i] != PatternByte(seed, i))
        {
            return false;
        }
    }
    return true;
}

// The blocks itest_plugin_alloc handed out and itest_plugin_free takes back:
// pointer -> size, in a fixed table, so the bookkeeping itself never
// allocates and a block can be freed from any thread. The capacity is far
// above what the workload keeps alive at once: one block per calling thread
// in the per-thread rounds, eight per thread when blocks cross threads.
constexpr size_t kRegistryCapacity = 64;

struct Slot
{
    void* ptr = nullptr;
    size_t size = 0;
};

Slot g_registry[kRegistryCapacity] = {};
size_t g_registryUsed = 0;
std::atomic_flag g_registryLock;

[[noreturn]] void Die(std::string_view what)
{
    // %.*s with the view's own length: a view need not be terminated.
    std::fprintf(stderr, "itest_plugin: %.*s\n", static_cast<int>(what.size()), what.data());
    std::abort();
}

[[noreturn]] void DieFullRegistry()
{
    std::fprintf(stderr, "itest_plugin: the registry is full: %zu live blocks, capacity %zu\n", g_registryUsed,
                 kRegistryCapacity);
    std::abort();
}

class RegistryLock
{
public:
    RegistryLock()
    {
        while (g_registryLock.test_and_set(std::memory_order_acquire))
        {
            // spin
        }
    }

    ~RegistryLock()
    {
        g_registryLock.clear(std::memory_order_release);
    }

    RegistryLock(const RegistryLock&) = delete;
    RegistryLock& operator=(const RegistryLock&) = delete;
};

size_t FindFreeSlot()
{
    for (size_t i = 0; i < kRegistryCapacity; i++)
    {
        if (g_registry[i].ptr == nullptr)
        {
            return i;
        }
    }
    return kRegistryCapacity;
}

size_t FindSlot(const void* ptr)
{
    for (size_t i = 0; i < kRegistryCapacity; i++)
    {
        if (g_registry[i].ptr == ptr)
        {
            return i;
        }
    }
    return kRegistryCapacity;
}

// `unsigned long` in the exported signatures and in the TLS variable is the
// interface's own spelling; the NOLINTs mark it.
unsigned long g_initCount = 0; // NOLINT(google-runtime-int)
void* g_canaries[kCanaryCount] = {};

// Runs inside the loader during dlopen: every allocation below goes through
// the process allocator, which the profiler replaces under LD_PRELOAD.
__attribute__((constructor)) void AllocateCanaries()
{
    for (size_t i = 0; i < kCanaryCount; i++)
    {
        void* ptr = malloc(kCanarySizes[i]); // NOLINT(cppcoreguidelines-no-malloc)
        if (ptr == nullptr)
        {
            Die("the constructor could not allocate a canary block");
        }
        g_canaries[i] = ptr;
        FillPattern(static_cast<uint8_t*>(ptr), kCanarySizes[i], SeedOf(ptr));
    }
    g_initCount++;
}

} // namespace

// Zero-initialized TLS: the first bump on a fresh thread returns exactly the
// added value, which the workload checks.
__thread unsigned long g_tls __attribute__((tls_model("global-dynamic"))); // NOLINT(google-runtime-int)

extern "C" {

PLUGIN_EXPORT unsigned long itest_plugin_init_count() // NOLINT(google-runtime-int)
{
    return g_initCount;
}

PLUGIN_EXPORT void* itest_plugin_alloc(size_t size)
{
    void* ptr = malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
    if (ptr == nullptr)
    {
        return nullptr;
    }
    {
        const RegistryLock lock;
        const size_t slot = FindFreeSlot();
        if (slot == kRegistryCapacity)
        {
            DieFullRegistry();
        }
        g_registry[slot] = Slot{ptr, size};
        g_registryUsed++;
    }
    FillPattern(static_cast<uint8_t*>(ptr), size, SeedOf(ptr));
    return ptr;
}

PLUGIN_EXPORT void itest_plugin_free(void* ptr)
{
    if (ptr == nullptr)
    {
        return;
    }
    size_t size = 0;
    {
        const RegistryLock lock;
        const size_t slot = FindSlot(ptr);
        if (slot == kRegistryCapacity)
        {
            Die("free of a pointer that was not allocated here");
        }
        size = g_registry[slot].size;
        g_registry[slot] = Slot{};
        g_registryUsed--;
    }
    if (!PatternMatches(static_cast<const uint8_t*>(ptr), size, SeedOf(ptr)))
    {
        Die("a block changed its pattern before its free");
    }
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
}

PLUGIN_EXPORT unsigned long itest_plugin_tls_bump(unsigned long add) // NOLINT(google-runtime-int)
{
    g_tls += add;
    return g_tls;
}

PLUGIN_EXPORT int itest_plugin_canaries_ok()
{
    for (size_t i = 0; i < kCanaryCount; i++)
    {
        const auto* bytes = static_cast<const uint8_t*>(g_canaries[i]);
        if (bytes == nullptr || !PatternMatches(bytes, kCanarySizes[i], SeedOf(bytes)))
        {
            return 0;
        }
    }
    return 1;
}

} // extern "C"

namespace
{

// The one line the destructor leaves in ITEST_PLUGIN_MARKER: the workload
// reads the file after the last dlclose to prove this function ran.
constexpr char kMarkerLine[] = "itest_plugin destructor ran\n";

// Writes the marker line with open, write and close, none of which allocate:
// the destructor stays off the heap for it.
void WriteMarker()
{
    const char* markerPath = std::getenv("ITEST_PLUGIN_MARKER");
    if (markerPath == nullptr)
    {
        Die("ITEST_PLUGIN_MARKER is not set");
    }
    const int fd = open(markerPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
    {
        Die("the destructor could not open the marker file");
    }
    const size_t lineLen = sizeof(kMarkerLine) - 1; // without the terminating NUL
    size_t written = 0;
    while (written < lineLen)
    {
        const ssize_t chunk = write(fd, kMarkerLine + written, lineLen - written);
        if (chunk <= 0)
        {
            Die("the destructor could not write the marker line");
        }
        written += static_cast<size_t>(chunk);
    }
    if (close(fd) != 0)
    {
        Die("the destructor could not close the marker file");
    }
}

// Runs inside the loader when the last dlclose drops the reference count to
// zero. The module cannot use the ledger or ICHECK, so a mistake here aborts
// with a message on stderr. Its allocations and frees are the point: they go
// through the process allocator, which the profiler replaces, while the
// profiler itself is being asked to let go of the module.
__attribute__((destructor)) void FreeCanaries()
{
    for (size_t i = 0; i < kCanaryCount; i++)
    {
        auto* bytes = static_cast<uint8_t*>(g_canaries[i]);
        if (bytes == nullptr)
        {
            Die("the destructor found a null canary block");
        }
        if (!PatternMatches(bytes, kCanarySizes[i], SeedOf(bytes)))
        {
            Die("a canary block changed its pattern before the destructor freed it");
        }
        free(bytes); // NOLINT(cppcoreguidelines-no-malloc)
        g_canaries[i] = nullptr;
    }

    // two more blocks of the module's own, through the same entry points the
    // workload uses: the pattern fill in itest_plugin_alloc and the check
    // inside itest_plugin_free make both calls observable
    void* small = itest_plugin_alloc(64);
    if (small == nullptr)
    {
        Die("the destructor could not allocate the 64-byte block");
    }
    itest_plugin_free(small);

    void* medium = itest_plugin_alloc(300);
    if (medium == nullptr)
    {
        Die("the destructor could not allocate the 300-byte block");
    }
    itest_plugin_free(medium);

    WriteMarker();
}

} // namespace
