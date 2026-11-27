#pragma once

// Ten tracked neighbour blocks shared by the stress workloads: allocated at
// the start of the run, re-checked once the workload is done, freed last.
// Damage to a neighbour's pattern fails the test at the next re-check; in
// the profiler-aware build the suite's per-block check adds the header the
// profiler keeps in front of the block.

#include "itest_support.h"

#include <array>
#include <cstddef>
#include <cstdlib>

namespace neighbours
{

constexpr size_t kCount = 10;
constexpr size_t kSize = 300;

// The neighbour blocks, in allocation order; they live for the whole run.
inline std::array<void*, kCount> g_blocks{};

inline void Allocate()
{
    for (size_t i = 0; i < kCount; i++)
    {
        void* ptr = malloc(kSize); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc for a neighbour block returned nullptr");
        itest::Blocks().Track(ptr, kSize);
        g_blocks[i] = ptr;
    }
    ICHECK(itest::Blocks().Count() == kCount, "the ledger does not hold every neighbour block");
}

inline void CheckAllAndFree()
{
    itest::Blocks().CheckAll();
    for (void* ptr : g_blocks)
    {
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }
}

} // namespace neighbours
