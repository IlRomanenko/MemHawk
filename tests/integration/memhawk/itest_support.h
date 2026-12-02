#pragma once

// Support for the LD_PRELOAD integration tests of libmemhawk: the profiler
// layer that the suite's workloads include.
//
// Black-box only: the on-block header layout is mirrored from
// source/memhawk/src/impl/alloc_info.h instead of including it, and the
// untouched glibc allocator is resolved through dlvsym(RTLD_NEXT).
//
// The two ledger hooks below teach the neutral ledger of
// ../contract/itest_support.h the profiler's expectations: what offset a
// block's header must carry (the note), and which header checks run for
// every tracked block. The ledger keeps its own bookkeeping in a static
// array: it must not call malloc, because every heap call in the test goes
// through the profiler under test and must stay out of the ledger's own
// bookkeeping.

#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <limits>
#include <link.h>

namespace itest::profiler
{

// The note of a tracked block: the offset the profiler's header must carry.
inline size_t NoteFor(size_t alignment, bool preserved);

// The per-block check of the profiler suite: the header of a tracked block.
inline void CheckBlock(void* ptr, size_t size, size_t alignment, size_t note, bool preserved);

} // namespace itest::profiler

#define ITEST_LEDGER_NOTE(alignment, preserved) ::itest::profiler::NoteFor((alignment), (preserved))
#define ITEST_BLOCK_EXTRA_CHECK(ptr, size, alignment, note, preserved)                                                 \
    ::itest::profiler::CheckBlock((ptr), (size), (alignment), (note), (preserved))

// The profiler exports the sized-free functions on any glibc: the shared
// workload must find them in this build.
#define ITEST_REQUIRE_SIZED_FREE 1

#include "../contract/itest_support.h"

namespace itest
{

// Mirror of memhawk::AllocInfo (impl/alloc_info.h): the profiler keeps it
// sizeof(AllocInfo) bytes in front of every user block, and the offset field
// holds the distance from the user pointer back to the raw allocation.
struct Header
{
    uint64_t size;
    uint32_t offset;
    uint32_t traceId;
};

static_assert(sizeof(Header) == 16, "Header must mirror memhawk::AllocInfo byte for byte");

// Mirror of i_stacktrace_tracker.h InvalidTraceId: blocks allocated before the
// profiler was constructed carry this id.
constexpr uint32_t kInvalidTraceId = std::numeric_limits<uint32_t>::max();

// Mirror of hawk_malloc.cpp AdditionalSize == sizeof(AllocInfo) == alignof(max_align_t).
constexpr size_t kHeaderOffset = 16;

enum class Mode
{
    Preload,
    Baseline,
    Excluded,
    Guard,
    Linked,
};

inline const char* ModeName(Mode mode)
{
    switch (mode)
    {
    case Mode::Preload:
        return "preload";
    case Mode::Baseline:
        return "baseline";
    case Mode::Excluded:
        return "excluded";
    case Mode::Guard:
        return "guard";
    case Mode::Linked:
        return "linked";
    }
    return "unknown";
}

// Offsets of user data inside a block: the profiler rounds sizeof(AllocInfo)
// up to the requested alignment.
inline size_t RawOffset(size_t alignment)
{
    return alignment <= kHeaderOffset ? kHeaderOffset : alignment;
}

// The profiler's header mirror, sizeof(AllocInfo) bytes before the user
// block, copied out by value: the mirror bytes sit before the beginning of
// the malloc'd object, plain pointer arithmetic there is UB, and clang
// -O3 -flto folds such loads to garbage. Round-tripping the address through
// an integer and copying the bytes out keeps the read alive.
inline Header RawHeaderOf(void* ptr)
{
    Header header{};
    const uintptr_t address = reinterpret_cast<uintptr_t>(ptr) - kHeaderOffset;
    const void* mirror = reinterpret_cast<const void*>(address);
    std::memcpy(&header, mirror, sizeof(header));
    return header;
}

inline Header HeaderOf(void* ptr)
{
    Header header = RawHeaderOf(ptr);
    if (header.traceId != kInvalidTraceId)
    {
        header.traceId &= ~(1U << 31); // strip the skipped flag (trace_id.h): a skipped block carries it and no id
    }
    return header;
}

template <typename Signature>
inline Signature ResolveOrdinary(const char* name)
{
    // RTLD_NEXT from the test binary skips the preloaded profiler, and the
    // GLIBC_2.2.5 version tag matches only libc's own definitions.
    void* resolved = dlvsym(RTLD_NEXT, name, "GLIBC_2.2.5");
    if (resolved == nullptr)
    {
        char message[128];
        std::snprintf(message, sizeof(message), "dlvsym(RTLD_NEXT) could not resolve %s", name);
        Fail(message, __FILE__, __LINE__);
    }
    return reinterpret_cast<Signature>(resolved);
}

// The allocator of the process underneath the profiler.
inline void* OrdinaryMalloc(size_t size)
{
    static const auto fn = ResolveOrdinary<void* (*)(size_t)>("malloc");
    return fn(size);
}

inline void OrdinaryFree(void* ptr)
{
    static const auto fn = ResolveOrdinary<void (*)(void*)>("free");
    fn(ptr);
}

inline size_t OrdinaryUsableSize(void* ptr)
{
    static const auto fn = ResolveOrdinary<size_t (*)(void*)>("malloc_usable_size");
    return fn(ptr);
}

// True when the profiler is injected: malloc resolves into libmemhawk.
inline bool HooksActive()
{
#if ITEST_SANITIZER_ALLOCATOR
    // The runtime of an ASan or TSan build defines malloc in the executable and serves it
    // from its own allocator, whatever LD_PRELOAD lists: the profiler's definitions are
    // shadowed and its hooks are never reached.
    return false;
#else
    static const bool cached = [] {
        Dl_info info{};
        if (dladdr(reinterpret_cast<void*>(&malloc), &info) == 0)
        {
            return false;
        }
        return info.dli_fname != nullptr && std::strstr(info.dli_fname, "libmemhawk") != nullptr;
    }();
    return cached;
#endif
}

// Only meaningful when HooksActive(): a fresh block must carry a real trace id.
inline bool ProfilerTracking()
{
    if (!HooksActive())
    {
        return false;
    }
    void* ptr = malloc(32); // NOLINT(cppcoreguidelines-no-malloc)
    if (ptr == nullptr)
    {
        return false;
    }
    const Header header = HeaderOf(ptr);
    // ids are handed out starting from 1; 0 means the header was left
    // untouched, kInvalidTraceId marks blocks from before the profiler was
    // constructed
    const bool tracking = header.traceId != 0 && header.traceId != kInvalidTraceId;
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    return tracking;
}

// True when itest_guardalloc sits after libmemhawk in the phdr order.
inline bool GuardLoadedAfterProfiler()
{
    struct PhdrOrder
    {
        int index = 0;
        int profiler = -1;
        int guard = -1;
    };

    static const bool cached = [] {
        PhdrOrder order;
        dl_iterate_phdr(
            [](struct dl_phdr_info* info, size_t, void* data) -> int {
                auto* found = static_cast<PhdrOrder*>(data);
                if (std::strstr(info->dlpi_name, "libmemhawk") != nullptr)
                {
                    found->profiler = found->index;
                }
                if (std::strstr(info->dlpi_name, "itest_guardalloc") != nullptr)
                {
                    found->guard = found->index;
                }
                found->index++;
                return 0;
            },
            &order);
        return order.profiler >= 0 && order.guard > order.profiler;
    }();
    return cached;
}

inline void CheckMode(Mode expected)
{
    const char* env = std::getenv("ITEST_MODE");
    const bool modeMatches = env != nullptr && std::strcmp(env, ModeName(expected)) == 0;

    const bool hooks = HooksActive();
    bool looksRight = false;
    switch (expected)
    {
    case Mode::Preload:
        looksRight = hooks && ProfilerTracking() && !GuardLoadedAfterProfiler();
        break;
    case Mode::Baseline:
        looksRight = !hooks;
        break;
    case Mode::Excluded:
        looksRight = hooks && !ProfilerTracking();
        break;
    case Mode::Guard:
        looksRight = hooks && ProfilerTracking() && GuardLoadedAfterProfiler();
        break;
    case Mode::Linked:
        looksRight = hooks && ProfilerTracking();
        break;
    }

    if (!modeMatches)
    {
        char message[128];
        std::snprintf(message, sizeof(message), "expected mode %s, got %s", ModeName(expected),
                      env != nullptr ? env : "<unset>");
        Fail(message, __FILE__, __LINE__);
    }
#if ITEST_SANITIZER_ALLOCATOR
    if (expected != Mode::Baseline)
    {
        FailFormatted(__FILE__, __LINE__,
                      "expected mode %s, but the %s runtime of this executable serves malloc itself: the profiler's "
                      "hooks cannot be reached",
                      ModeName(expected), ITEST_SANITIZER_RUNTIME);
    }
#endif
    if (!looksRight)
    {
        // the mode name matches, but the process does not look like it
        char message[128];
        std::snprintf(message, sizeof(message), "expected mode %s, got %s (hooks active=%d, tracking=%d, guard=%d)",
                      ModeName(expected), env != nullptr ? env : "<unset>", static_cast<int>(hooks),
                      static_cast<int>(ProfilerTracking()), static_cast<int>(GuardLoadedAfterProfiler()));
        Fail(message, __FILE__, __LINE__);
    }
}

// The mode the registration declared in ITEST_MODE, or the fallback when it is
// unset or unknown. One matrix binary runs in every mode, so it takes its mode
// from the environment and lets CheckMode verify the process matches.
inline Mode ModeFromEnv(Mode fallback)
{
    const char* env = std::getenv("ITEST_MODE");
    if (env == nullptr)
    {
        return fallback;
    }
    for (const Mode mode : {Mode::Preload, Mode::Baseline, Mode::Excluded, Mode::Guard, Mode::Linked})
    {
        if (std::strcmp(env, ModeName(mode)) == 0)
        {
            return mode;
        }
    }
    return fallback;
}

// The mode of this run, for the ledger's own header checks: the registration
// declared it in ITEST_MODE and CheckMode has verified the process matches.
inline Mode RunMode()
{
    static const Mode cached = ModeFromEnv(Mode::Preload);
    return cached;
}

} // namespace itest

namespace itest::profiler
{

// The trace id of a tracked block's header, for the mode of this run. The
// profiler records a block by writing an id of its own there, and only a
// tracked block is checked: in excluded mode the hooks run but the
// profiler is absent, so the id must still be the 0 the block was
// created with; in every other mode the id must be a real one, never the
// 0 of an unrecorded block and never the InvalidTraceId of a pre-init
// block. Without the profiler (baseline) there is no header to judge.
inline void CheckTraceId(void* ptr, const Header& header)
{
    switch (RunMode())
    {
    case Mode::Baseline:
        break;
    case Mode::Excluded:
        if (header.traceId != 0)
        {
            FailFormatted(__FILE__, __LINE__,
                          "the trace id of a block is %u in %s mode, where the profiler is absent and must "
                          "leave every id at 0, at %p",
                          header.traceId, ModeName(Mode::Excluded), ptr);
        }
        break;
    case Mode::Preload:
    case Mode::Guard:
    case Mode::Linked:
        if (header.traceId == 0 || header.traceId == kInvalidTraceId)
        {
            FailFormatted(__FILE__, __LINE__,
                          "the trace id of a block is %u in %s mode, where the profiler must record every "
                          "block with an id of its own, at %p",
                          header.traceId, ModeName(RunMode()), ptr);
        }
        break;
    }
}

inline size_t NoteFor(size_t alignment, bool /*preserved*/)
{
    return RawOffset(alignment);
}

inline void CheckBlock(void* ptr, size_t size, size_t alignment, size_t note, bool preserved)
{
    if (!HooksActive())
    {
        return;
    }

    // the profiler keeps the header at ptr - sizeof(AllocInfo) for every
    // block, and stores the distance to the raw allocation in the offset
    // field (hawk_free reads it exactly like this); the ledger's note holds
    // the expected offset, and 0 stands for the ordinary offset of the
    // block's alignment
    const Header header = HeaderOf(ptr);
    const size_t offset = note != 0 ? note : RawOffset(alignment);
    if (preserved)
    {
        if (header.size < size)
        {
            FailFormatted(__FILE__, __LINE__,
                          "the header size is smaller than the requested size: header %" PRIu64 ", ledger %zu at %p",
                          header.size, size, ptr);
        }
        // the marker lasts until a realloc hands the block over, and the
        // realloc registers the block afresh as a tracked one
        ICHECK(header.traceId == kInvalidTraceId, "the pre-init block does not carry the invalid trace id");
    }
    else
    {
        if (header.size != size)
        {
            FailFormatted(__FILE__, __LINE__,
                          "the header size does not match the requested size: header %" PRIu64 ", ledger %zu at %p",
                          header.size, size, ptr);
        }
        CheckTraceId(ptr, header);
    }
    if (header.offset != offset)
    {
        FailFormatted(__FILE__, __LINE__, "the header offset does not match: header %u, ledger %zu at %p",
                      header.offset, offset, ptr);
    }
    ICHECK(reinterpret_cast<uintptr_t>(ptr) % 16 == 0, "the user pointer is not 16-aligned");
    ICHECK((reinterpret_cast<uintptr_t>(ptr) - offset) % kHeaderOffset == 0, "the header is not 16-aligned");

    if (!preserved && !GuardLoadedAfterProfiler())
    {
        ICHECK(OrdinaryUsableSize(static_cast<uint8_t*>(ptr) - offset) >= offset + size,
               "the usable size of the raw block is smaller than offset + size");
    }
}

} // namespace itest::profiler
