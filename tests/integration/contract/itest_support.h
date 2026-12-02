#pragma once

// Allocator-neutral support for the itest suites: the test name, the failure
// helpers and the ledger that tracks every allocation of a test.
//
// The ledger fills each block with a per-block byte pattern and re-verifies
// it, and hands every registered block to the suite's per-block hook
// (ITEST_BLOCK_EXTRA_CHECK), where a suite adds what it alone knows about a
// block.
//
// The ledger keeps its bookkeeping in a static array: it must not call
// malloc, because every heap call in the test goes through the allocator
// under test and must stay out of the ledger's own bookkeeping.

#include <sys/resource.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <string_view>
#include <unistd.h>

// The ASan and TSan builds link the sanitizer runtime into the executable. The runtime
// defines malloc there and serves every allocation from its own allocator: no preloaded
// library can replace it, and the allocator under test is the runtime's.
#ifdef __has_feature
#if __has_feature(address_sanitizer)
#define ITEST_SANITIZER_ALLOCATOR 1
#define ITEST_SANITIZER_RUNTIME "AddressSanitizer"
#elif __has_feature(thread_sanitizer)
#define ITEST_SANITIZER_ALLOCATOR 1
#define ITEST_SANITIZER_RUNTIME "ThreadSanitizer"
#else
#define ITEST_SANITIZER_ALLOCATOR 0
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define ITEST_SANITIZER_ALLOCATOR 1
#define ITEST_SANITIZER_RUNTIME "AddressSanitizer"
#elif defined(__SANITIZE_THREAD__)
#define ITEST_SANITIZER_ALLOCATOR 1
#define ITEST_SANITIZER_RUNTIME "ThreadSanitizer"
#else
#define ITEST_SANITIZER_ALLOCATOR 0
#endif

namespace itest
{

inline char g_testName[64] = {};

// The core dump limit the process started with. Init reads it before it applies the core dump
// policy, so that a check can tell what the policy changed.
inline rlimit g_coreLimitAtStart{};

inline const char* TestName()
{
    return g_testName[0] == '\0' ? "itest" : g_testName;
}

// Ends the process without running atexit handlers or static destructors:
// in a fork child those would run, on a copy of the parent's state, the
// destructor of a library that was loaded before main, and in a worker thread
// they race the teardown of main. Both output streams are flushed first,
// because _Exit drops what the C runtime would have written on exit().
[[noreturn]] inline void Fail(std::string_view message, const char* file, int line)
{
    // %.*s with the view's own length: a view need not be terminated.
    std::fprintf(stderr, "FAIL %s: %.*s (%s:%d)\n", TestName(), static_cast<int>(message.size()), message.data(), file,
                 line);
    std::fflush(stderr);
    std::fflush(stdout);
    std::_Exit(1);
}

// Fails like Fail() with a formatted message.
template <typename... Args>
[[noreturn]] inline void FailFormatted(const char* file, int line, const char* format, const Args&... args)
{
    char message[160];
    std::snprintf(message, sizeof(message), format, args...);
    Fail(message, file, line);
}

// The core dump limit of this process. Fails the test when it cannot be read.
inline rlimit ReadCoreLimit()
{
    rlimit limit{};
    if (getrlimit(RLIMIT_CORE, &limit) != 0)
    {
        Fail("could not read the core dump limit", __FILE__, __LINE__);
    }
    return limit;
}

// Set the soft core dump limit to zero unless ITEST_CORE_DUMPS=1. The hard
// limit is preserved, and child processes inherit both limits.
inline void ApplyCoreDumpPolicy(const rlimit& current)
{
    const char* const requested = std::getenv("ITEST_CORE_DUMPS");
    if (requested == nullptr || requested[0] == '\0' || std::strcmp(requested, "0") == 0)
    {
        rlimit lowered = current;
        lowered.rlim_cur = 0;
        if (setrlimit(RLIMIT_CORE, &lowered) != 0)
        {
            Fail("could not lower the core dump limit", __FILE__, __LINE__);
        }
        return;
    }
    if (std::strcmp(requested, "1") != 0)
    {
        Fail("ITEST_CORE_DUMPS must be 0 or 1", __FILE__, __LINE__);
    }
}

// True when the object dladdr describes is the main executable, the first object
// dl_iterate_phdr reports. dladdr names the start of the executable's lowest loadable
// segment, which equals its load offset only when that segment begins at zero: a
// non-position-independent executable loads at offset zero and starts higher.
inline bool InExecutable(const Dl_info& info)
{
    struct MapStart
    {
        uintptr_t reported = 0;
        uintptr_t pageMask = 0;
        uintptr_t start = ~uintptr_t{0};
    };
    MapStart map{};
    map.reported = reinterpret_cast<uintptr_t>(info.dli_fbase);
    const int64_t pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0)
    {
        Fail("could not read the page size", __FILE__, __LINE__);
    }
    map.pageMask = static_cast<uintptr_t>(pageSize) - 1;
    dl_iterate_phdr(
        [](dl_phdr_info* object, size_t, void* data) -> int {
            auto* state = static_cast<MapStart*>(data);
            const uintptr_t base = static_cast<uintptr_t>(object->dlpi_addr);
            for (unsigned i = 0; i < object->dlpi_phnum; ++i)
            {
                const ElfW(Phdr)& segment = object->dlpi_phdr[i];
                if (segment.p_type == PT_LOAD)
                {
                    state->start = std::min(state->start, base + (segment.p_vaddr & ~state->pageMask));
                }
            }
            return 1;
        },
        &map);
    return map.reported == map.start;
}

// Fails unless malloc comes from the allocator ITEST_EXPECT_ALLOCATOR names: "libc",
// "sanitizer" for the runtime of an ASan or TSan build, which defines malloc in the
// executable, or the path of a preloaded library. Unset, it expects nothing.
inline void CheckMallocProvider()
{
    const char* expected = std::getenv("ITEST_EXPECT_ALLOCATOR");
    if (expected == nullptr)
    {
        return;
    }

    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&std::malloc), &info) == 0 || info.dli_fname == nullptr)
    {
        Fail("could not identify the malloc provider", __FILE__, __LINE__);
    }
    const bool runtimeHere = ITEST_SANITIZER_ALLOCATOR != 0 && InExecutable(info);
    if (std::strcmp(expected, "sanitizer") == 0)
    {
        if (!runtimeHere)
        {
            FailFormatted(__FILE__, __LINE__,
                          "malloc provider mismatch: expected the sanitizer runtime in the executable, got %s",
                          info.dli_fname);
        }
        return;
    }

    const char* slash = std::strrchr(info.dli_fname, '/');
    const char* basename = slash == nullptr ? info.dli_fname : slash + 1;
    if (std::strcmp(expected, "libc") == 0 && std::strcmp(basename, "libc.so.6") == 0)
    {
        return;
    }
    struct stat expectedFile{};
    struct stat actualFile{};
    if (stat(expected, &expectedFile) == 0 && stat(info.dli_fname, &actualFile) == 0 &&
        expectedFile.st_dev == actualFile.st_dev && expectedFile.st_ino == actualFile.st_ino)
    {
        return;
    }
#if ITEST_SANITIZER_ALLOCATOR
    if (InExecutable(info))
    {
        // the reason comes first: the paths that follow can fill the whole message
        FailFormatted(__FILE__, __LINE__,
                      "malloc provider mismatch: %s serves malloc from inside this executable, expected %s, got %s",
                      ITEST_SANITIZER_RUNTIME, expected, info.dli_fname);
    }
#endif
    FailFormatted(__FILE__, __LINE__, "malloc provider mismatch: expected %s, got %s", expected, info.dli_fname);
}

inline void Init(const char* testName)
{
    std::snprintf(g_testName, sizeof(g_testName), "%s", testName);
    g_coreLimitAtStart = ReadCoreLimit();
    ApplyCoreDumpPolicy(g_coreLimitAtStart);
    CheckMallocProvider();
}

// Heaptrack may clear LD_PRELOAD at startup. Self-exec workloads restore it
// before forking so the fresh image still exercises the requested provider.
// "libc" and "sanitizer" name no file: there is nothing to restore.
inline void RestoreAllocatorForExec()
{
    const char* expected = std::getenv("ITEST_EXPECT_ALLOCATOR");
    const bool isFile = expected != nullptr && std::strcmp(expected, "libc") != 0 &&
                        std::strcmp(expected, "sanitizer") != 0;
    if (isFile && setenv("LD_PRELOAD", expected, 1) != 0)
    {
        Fail("could not set LD_PRELOAD for the exec child", __FILE__, __LINE__);
    }
}

} // namespace itest

#define ICHECK(condition, message)                                                                                     \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            itest::Fail((message), __FILE__, __LINE__);                                                                \
        }                                                                                                              \
    } while (false)

namespace itest
{

namespace detail
{

constexpr uint64_t Mix64(uint64_t value)
{
    value ^= value >> 30;
    value *= 0xBF58476D1CE4E5B9ULL;
    value ^= value >> 27;
    value *= 0x94D049BB133111EBULL;
    value ^= value >> 31;
    return value;
}

// The block pattern: a 64-bit mix of the block seed and the word index.
constexpr uint64_t PatternWord(uint64_t seed, uint64_t wordIndex)
{
    return Mix64(seed + wordIndex * 0x9E3779B97F4A7C15ULL);
}

inline uint8_t PatternByte(uint64_t seed, size_t index)
{
    return static_cast<uint8_t>(PatternWord(seed, index / sizeof(uint64_t)) >> ((index % sizeof(uint64_t)) * 8));
}

inline void FillPattern(uint8_t* data, size_t size, uint64_t seed)
{
    for (size_t i = 0; i < size;)
    {
        const size_t chunk = std::min<size_t>(sizeof(uint64_t), size - i);
        const uint64_t word = PatternWord(seed, i / sizeof(uint64_t));
        std::memcpy(data + i, &word, chunk);
        i += chunk;
    }
}

inline bool PatternMatches(const uint8_t* data, size_t size, uint64_t seed, size_t* mismatchIndex)
{
    uint8_t expected[sizeof(uint64_t)] = {};
    for (size_t i = 0; i < size;)
    {
        const size_t chunk = std::min<size_t>(sizeof(uint64_t), size - i);
        const uint64_t word = PatternWord(seed, i / sizeof(uint64_t));
        std::memcpy(expected, &word, sizeof(expected));
        if (std::memcmp(data + i, expected, chunk) != 0)
        {
            for (size_t byte = 0; byte < chunk; byte++)
            {
                if (data[i + byte] != PatternByte(seed, i + byte))
                {
                    *mismatchIndex = i + byte;
                    return false;
                }
            }
        }
        i += chunk;
    }
    return true;
}

inline uint64_t SeedOf(const void* ptr)
{
    return Mix64(reinterpret_cast<uintptr_t>(ptr) ^ 0xD1B54A32D192ED03ULL);
}

class LockGuard
{
public:
    explicit LockGuard(std::atomic_flag& lock) : m_lock(lock)
    {
        while (m_lock.test_and_set(std::memory_order_acquire))
        {
            // spin
        }
    }

    ~LockGuard()
    {
        m_lock.clear(std::memory_order_release);
    }

    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;

private:
    std::atomic_flag& m_lock;
};

} // namespace detail

// The alignment of a plain allocation, tagged as 0: the alignment malloc
// itself promises, not one fixed value. A block larger than a pointer is
// aligned to alignof(std::max_align_t); a block of up to eight bytes only to
// alignof(void*), because jemalloc and tcmalloc align a block of up to eight
// bytes to eight.
constexpr size_t kMallocAlignment = 0;

// The two points where a suite hooks the ledger: what a registered block's
// note is, and what else to check on every registered block. A suite defines
// both before it includes this header; these defaults are the neutral ones.
#ifndef ITEST_LEDGER_NOTE
#define ITEST_LEDGER_NOTE(alignment, preserved) size_t{0}
#endif
#ifndef ITEST_BLOCK_EXTRA_CHECK
#define ITEST_BLOCK_EXTRA_CHECK(ptr, size, alignment, note, preserved) ((void)0)
#endif

// Whether the suite requires the sized-free functions in the running process.
// MemHawk exports free_sized and free_aligned_sized, so the profiler-aware
// build must find them; a glibc older than 2.43 has none, and neither has an
// allocator that does not interpose them. A suite defines it before including
// this header.
#ifndef ITEST_REQUIRE_SIZED_FREE
#define ITEST_REQUIRE_SIZED_FREE 0
#endif

inline size_t Huge()
{
    // read through a volatile, so the compiler cannot fold calls with this size
    static const volatile size_t huge = SIZE_MAX - 8;
    return huge;
}

// Tracks every allocation of a test: fills each block with a per-block byte
// pattern and re-verifies it, and hands every registered block to the suite's
// per-block check.
class Ledger
{
public:
    constexpr Ledger() = default;

    void Track(void* ptr, size_t size, size_t alignment = kMallocAlignment)
    {
        ICHECK(ptr != nullptr, "cannot track a null block");
        const detail::LockGuard lock(m_lock);
        Register(ptr, size, alignment, detail::SeedOf(ptr), false, ITEST_LEDGER_NOTE(alignment, false));
    }

    void TrackZeroed(void* ptr, size_t size, size_t alignment = kMallocAlignment)
    {
        ICHECK(ptr != nullptr, "cannot track a null block");
        const auto* bytes = static_cast<const uint8_t*>(ptr);
        for (size_t i = 0; i < size; i++)
        {
            if (bytes[i] != 0)
            {
                FailFormatted(__FILE__, __LINE__, "the zeroed block contains a non-zero byte: index %zu of %zu at %p",
                              i, size, ptr);
            }
        }
        const detail::LockGuard lock(m_lock);
        Register(ptr, size, alignment, detail::SeedOf(ptr), false, ITEST_LEDGER_NOTE(alignment, false));
    }

    // The block already holds its pattern: written before the ledger could be
    // used, when neither the ledger nor its lock existed. The workload filled
    // it with the ledger's pattern itself (detail::SeedOf plus
    // detail::FillPattern), so Check verifies its content like any other
    // block's. The size is a lower bound: an allocator may hand out a
    // preserved block larger than the request, and the workload could not
    // fill the rest itself, because the block existed before the ledger could
    // be used.
    void TrackPreserve(void* ptr, size_t size, size_t alignment = kMallocAlignment)
    {
        ICHECK(ptr != nullptr, "cannot track a null block");
        const detail::LockGuard lock(m_lock);
        Register(ptr, size, alignment, detail::SeedOf(ptr), true, ITEST_LEDGER_NOTE(alignment, true));
    }

    void Check(void* ptr)
    {
        ICHECK(ptr != nullptr, "cannot check a null block");
        const detail::LockGuard lock(m_lock);
        const Entry* entry = Find(ptr);
        if (entry == nullptr)
        {
            FailFormatted(__FILE__, __LINE__, "the block %p was not tracked", ptr);
        }
        CheckEntry(*entry);
    }

    void CheckAll()
    {
        const detail::LockGuard lock(m_lock);
        for (const Entry& entry : m_entries)
        {
            if (entry.used)
            {
                CheckEntry(entry);
            }
        }
    }

    // Check, then drop: call right before free.
    void Forget(void* ptr)
    {
        ICHECK(ptr != nullptr, "cannot forget a null block");
        Check(ptr);
        const detail::LockGuard lock(m_lock);
        Entry* entry = Find(ptr);
        if (entry == nullptr)
        {
            FailFormatted(__FILE__, __LINE__, "the block %p was not tracked", ptr);
        }
        *entry = Entry{};
        m_count--;
    }

    // Call after realloc(oldPtr, newSize) returned newPtr. The bytes up to
    // min(old, new) must still hold the old pattern; the new registration
    // keeps the old seed, with the allocator's own alignment and a fresh
    // pattern: an ordinary realloc does not keep an extended alignment (glibc
    // loses it when it moves the block). The note carries over, unless the old
    // block was preserved: a preserved block comes back as a fresh ordinary
    // one. The per-block hook then checks the new block; the old block cannot
    // have it: it is gone once realloc has returned.
    void Reallocated(void* oldPtr, void* newPtr, size_t newSize)
    {
        ICHECK(oldPtr != nullptr, "cannot reallocate a null old block");
        ICHECK(newPtr != nullptr, "cannot reallocate a null new block");
        const detail::LockGuard lock(m_lock);
        Entry* entry = Find(oldPtr);
        if (entry == nullptr)
        {
            FailFormatted(__FILE__, __LINE__, "the reallocated block %p was not tracked (new block %p)", oldPtr,
                          newPtr);
        }
        const uint64_t seed = entry->seed;
        const size_t note = entry->preserved ? size_t{0} : entry->note;
        const size_t kept = std::min(entry->size, newSize);
        size_t mismatch = 0;
        if (!detail::PatternMatches(static_cast<const uint8_t*>(newPtr), kept, seed, &mismatch))
        {
            FailFormatted(__FILE__, __LINE__,
                          "realloc did not preserve the bytes up to min(old, new): byte %zu of %zu at %p", mismatch,
                          kept, newPtr);
        }
        *entry = Entry{};
        m_count--;
        Register(newPtr, newSize, kMallocAlignment, seed, false, note);
        ITEST_BLOCK_EXTRA_CHECK(newPtr, newSize, kMallocAlignment, note, false);
    }

    size_t Size(void* ptr)
    {
        const detail::LockGuard lock(m_lock);
        const Entry* entry = Find(ptr);
        if (entry == nullptr)
        {
            FailFormatted(__FILE__, __LINE__, "the block %p was not tracked", ptr);
        }
        return entry->size;
    }

    size_t Count()
    {
        const detail::LockGuard lock(m_lock);
        return m_count;
    }

    bool Tracks(void* ptr)
    {
        const detail::LockGuard lock(m_lock);
        return Find(ptr) != nullptr;
    }

private:
    static constexpr size_t kCapacity = 4096;

    struct Entry
    {
        void* ptr = nullptr;
        uint64_t seed = 0;
        size_t size = 0;
        size_t alignment = 0;
        size_t note = 0;
        bool preserved = false;
        bool used = false;
    };

    void Register(void* ptr, size_t size, size_t alignment, uint64_t seed, bool preserved, size_t note)
    {
        // User regions of live blocks must never overlap. The check compares
        // only the pattern-filled bytes: glibc's usable size legitimately
        // reaches into the next chunk's prev_size field, and header areas of
        // adjacent chunks touch by design, so wider regions would false-fire.
        const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
        const uintptr_t stop = start + size;
        if (size != 0)
        {
            for (const Entry& entry : m_entries)
            {
                if (!entry.used || entry.size == 0)
                {
                    continue;
                }
                const uintptr_t entryStart = reinterpret_cast<uintptr_t>(entry.ptr);
                const uintptr_t entryStop = entryStart + entry.size;
                if (start < entryStop && entryStart < stop)
                {
                    FailFormatted(__FILE__, __LINE__,
                                  "tracked blocks overlap: new [%zx, %zx) (ptr %p, size %zu) vs tracked [%zx, %zx) "
                                  "(ptr %p, size %zu)",
                                  start, stop, ptr, size, entryStart, entryStop, entry.ptr, entry.size);
                }
            }
        }

        Entry* slot = FindFree();
        if (slot == nullptr)
        {
            FailFormatted(__FILE__, __LINE__, "the ledger is full: capacity %zu, count %zu", kCapacity, m_count);
        }
        slot->ptr = ptr;
        slot->seed = seed;
        slot->size = size;
        slot->alignment = alignment;
        slot->note = note;
        slot->preserved = preserved;
        slot->used = true;
        m_count++;

        if (!preserved)
        {
            detail::FillPattern(static_cast<uint8_t*>(ptr), size, seed);
        }
    }

    void CheckEntry(const Entry& entry)
    {
        // every live block must still hold its pattern, a preserved block
        // included: its workload filled it with the ledger's pattern before
        // the ledger could be used
        size_t mismatch = 0;
        if (!detail::PatternMatches(static_cast<const uint8_t*>(entry.ptr), entry.size, entry.seed, &mismatch))
        {
            FailFormatted(__FILE__, __LINE__, "pattern: byte %zu of %zu at %p differs", mismatch, entry.size,
                          entry.ptr);
        }

        // A block registered with an alignment must honor it. The
        // kMallocAlignment tag defers to what malloc itself promises:
        // alignof(std::max_align_t) for a block larger than a pointer,
        // alignof(void*) for one of up to eight bytes.
        const bool registered = entry.alignment != kMallocAlignment;
        size_t promised = entry.alignment;
        if (!registered)
        {
            promised = entry.size > alignof(void*) ? alignof(std::max_align_t) : alignof(void*);
        }
        if (reinterpret_cast<uintptr_t>(entry.ptr) % promised != 0)
        {
            FailFormatted(__FILE__, __LINE__, "the block at %p is not aligned to %zu, the alignment %s", entry.ptr,
                          promised,
                          registered ? "it was registered with" : "malloc itself promises for a block of this size");
        }
        ITEST_BLOCK_EXTRA_CHECK(entry.ptr, entry.size, entry.alignment, entry.note, entry.preserved);
    }

    Entry* Find(void* ptr)
    {
        for (Entry& entry : m_entries)
        {
            if (entry.used && entry.ptr == ptr)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    Entry* FindFree()
    {
        for (Entry& entry : m_entries)
        {
            if (!entry.used)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    std::array<Entry, kCapacity> m_entries{};
    size_t m_count = 0;
    std::atomic_flag m_lock;
};

inline Ledger& Blocks()
{
    static Ledger ledger;
    return ledger;
}

} // namespace itest
