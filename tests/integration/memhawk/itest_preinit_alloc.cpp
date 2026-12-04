// Pre-init allocations handed over to the initialized path.
//
// .preinit_array of the executable runs before the preloaded library's
// constructor, so every allocation made there takes the profiler's mmap
// fallback (source/memhawk/src/hawk_malloc.cpp): the block carries the marker
// traceId == InvalidTraceId, and for an aligned family the header size is the
// rest of the mapping, so it can exceed the request. After initialization the
// same pointers must keep working: the ledger registers them through
// TrackPreserve, and the first realloc hands each block over to the tracked
// path — the InvalidTraceId branch of hawk_realloc replaces it with a fresh
// plain malloc block (header offset 16), keeps the content and unmaps the old
// mapping. The untouched block is freed still carrying the marker, which
// exercises the InvalidTraceId branch of hawk_free after initialization.

#include "itest_support.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <unistd.h>

namespace
{

// One allocation made in .preinit_array: the user pointer, the size the call
// asked for (a lower bound for the block) and the alignment its family
// guarantees.
struct PreInitBlock
{
    void* ptr;
    size_t requested;
    size_t alignment;
};

constexpr size_t kMallocSize = 100;
constexpr size_t kCallocCount = 9;
constexpr size_t kCallocElement = 13;
constexpr size_t kAlignedAlign = 4096;
constexpr size_t kAlignedSize = 300;
constexpr size_t kMemalignAlign = 64;
constexpr size_t kMemalignSize = 200;
constexpr size_t kVallocSize = 5000;
constexpr size_t kPvallocSize = 5000;
constexpr size_t kUntouchedSize = 140;

constexpr size_t kBlockCount = 7;
// The last block is never realloc'd.
constexpr size_t kUntouchedIndex = kBlockCount - 1;
constexpr size_t kFreshCount = 20;

constinit std::array<PreInitBlock, kBlockCount> g_blocks{};
constinit const char* g_preInitFailure = nullptr;
// Whether the calloc made in .preinit_array came back zeroed. Its content is
// covered with the ledger's pattern right after the call, so the zero fill can
// be observed only there; main reports the answer.
constinit bool g_callocWasZero = true;

// volatile: the compiler must load it at every call, so it cannot fold the
// realloc away under -O3 -flto; and it stays a plain load for the runtime
void* (*volatile ReallocFn)(void*, size_t) = &realloc;

// The pattern the ledger expects: TrackPreserve seeds its entry with SeedOf(),
// so Check verifies a pre-init block's content against exactly this pattern,
// and Reallocated verifies the bytes a following realloc keeps against it.
// Plain byte writes only: this runs before the profiler's constructor, so
// neither the ledger nor ICHECK is available here.
void FillInline(void* ptr, size_t size)
{
    itest::detail::FillPattern(static_cast<uint8_t*>(ptr), size, itest::detail::SeedOf(ptr));
}

void AllocatePreInitBlocks()
{
    // volatile function pointers: at -O3 -flto the optimizer deletes
    // allocation calls it can prove pointless, so every call meant to happen
    // stays indirect
    auto* volatile mallocFn = &malloc;
    auto* volatile callocFn = &calloc;
    auto* volatile alignedAllocFn = &aligned_alloc;
    auto* volatile posixMemalignFn = &posix_memalign;
    auto* volatile vallocFn = &valloc;
    auto* volatile pvallocFn = &pvalloc;

    const size_t pageSize = static_cast<size_t>(getpagesize());
    size_t next = 0;
    // every non-null result is recorded right away: main reports
    // g_preInitFailure and stops before reading the table, so the entries
    // behind a failure are never used
    const auto store = [&](void* ptr, size_t requested, size_t alignment, const char* what) {
        if (ptr == nullptr)
        {
            if (g_preInitFailure == nullptr)
            {
                g_preInitFailure = what;
            }
            return;
        }
        FillInline(ptr, requested);
        g_blocks[next] = PreInitBlock{ptr, requested, alignment};
        next++;
    };

    store(mallocFn(kMallocSize), kMallocSize, itest::kMallocAlignment,
          "malloc(100) returned nullptr in .preinit_array");
    {
        void* ptr = callocFn(kCallocCount, kCallocElement);
        // volatile reads: neither the ledger nor ICHECK exists yet, and the
        // bytes must really be looked at before FillInline covers them
        if (ptr != nullptr)
        {
            const auto* bytes = static_cast<const volatile uint8_t*>(ptr);
            for (size_t i = 0; i < kCallocCount * kCallocElement; i++)
            {
                g_callocWasZero = g_callocWasZero && bytes[i] == 0;
            }
        }
        store(ptr, kCallocCount * kCallocElement, itest::kMallocAlignment,
              "calloc(9, 13) returned nullptr in .preinit_array");
    }
    store(alignedAllocFn(kAlignedAlign, kAlignedSize), kAlignedSize, kAlignedAlign,
          "aligned_alloc(4096, 300) returned nullptr in .preinit_array");
    {
        void* ptr = nullptr;
        if (posixMemalignFn(&ptr, kMemalignAlign, kMemalignSize) != 0)
        {
            ptr = nullptr;
        }
        store(ptr, kMemalignSize, kMemalignAlign, "posix_memalign(64, 200) failed in .preinit_array");
    }
    store(vallocFn(kVallocSize), kVallocSize, pageSize, "valloc(5000) returned nullptr in .preinit_array");
    store(pvallocFn(kPvallocSize), kPvallocSize, pageSize, "pvalloc(5000) returned nullptr in .preinit_array");
    store(mallocFn(kUntouchedSize), kUntouchedSize, itest::kMallocAlignment,
          "malloc(140) returned nullptr in .preinit_array");
}

// The executable's ELF preinit array runs before the preloaded library's constructor.
[[gnu::used, gnu::section(".preinit_array")]] void (*const preinitAllocations)() = AllocatePreInitBlocks;

} // namespace

int main()
{
    itest::Init("itest_preinit_alloc");

    if (g_preInitFailure != nullptr)
    {
        std::fprintf(stderr, "%s\n", g_preInitFailure);
        return EXIT_FAILURE;
    }
    ICHECK(g_callocWasZero, "calloc(9, 13) in .preinit_array returned a block that is not all zero");

    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it; without the
    // profiler the pre-init phase has no header to verify
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));

    // volatile function pointers, for the same reason as in the preinit function
    auto* volatile mallocFn = &malloc;

    // after initialization every pre-init block still carries the marker and
    // its pattern, and the profiler's header describes it; the ledger checks
    // the alignment of every block it tracks, and its per-block hook checks
    // the header offset, whose value the block's family fixes — 16 for malloc
    // and calloc, otherwise RawOffset(alignment)
    for (const PreInitBlock& block : g_blocks)
    {
        const itest::Header header = itest::HeaderOf(block.ptr);
        ICHECK(header.traceId == itest::kInvalidTraceId, "the pre-init block does not carry the invalid trace id");
        itest::Blocks().TrackPreserve(block.ptr, block.requested, block.alignment);
        // pattern, alignment and header, the offset included
        itest::Blocks().Check(block.ptr);
        ICHECK(malloc_usable_size(block.ptr) >= block.requested,
               "the usable size of the pre-init block is smaller than the request");
    }

    // the first realloc hands each block over to the initialized path: a fresh
    // plain malloc block with the content kept and the old mapping unmapped;
    // the second one is an ordinary tracked-to-tracked realloc
    for (size_t i = 0; i < kUntouchedIndex; i++)
    {
        PreInitBlock& block = g_blocks[i];

        const auto original = itest::Blocks().PrepareReallocation(block.ptr);
        void* grown = ReallocFn(block.ptr, block.requested * 2);
        ICHECK(grown != nullptr, "realloc(grow) of a pre-init block returned nullptr");
        itest::Blocks().Reallocated(original, grown, block.requested * 2);

        const auto resized = itest::Blocks().PrepareReallocation(grown);
        void* shrunk = ReallocFn(grown, block.requested / 2);
        ICHECK(shrunk != nullptr, "realloc(shrink) of a handed-over block returned nullptr");
        itest::Blocks().Reallocated(resized, shrunk, block.requested / 2);

        ICHECK(itest::HeaderOf(shrunk).traceId != itest::kInvalidTraceId,
               "the block handed over by realloc still carries the invalid trace id");
        // the check itself looks at a fresh allocation: tracking must still be
        // on after the hand-over
        ICHECK(itest::ProfilerTracking(), "tracking is not on after the hand-over (checked with a fresh allocation)");
        block.ptr = shrunk;
    }

    // fresh tracked traffic interleaved with checks of the handed-over blocks
    std::array<void*, kFreshCount> fresh{};
    for (size_t i = 0; i < kFreshCount; i++)
    {
        const size_t size = 64 + i * 8;
        fresh[i] = mallocFn(size);
        ICHECK(fresh[i] != nullptr, "malloc of a fresh block returned nullptr");
        itest::Blocks().Track(fresh[i], size);
        itest::Blocks().Check(g_blocks[i % kUntouchedIndex].ptr);
    }

    itest::Blocks().CheckAll();

    for (void* ptr : fresh)
    {
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }
    for (const PreInitBlock& block : g_blocks)
    {
        itest::Blocks().Forget(block.ptr);
        free(block.ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }

    ICHECK(itest::Blocks().Count() == 0, "the ledger is not empty at the end");
    return EXIT_SUCCESS;
}
