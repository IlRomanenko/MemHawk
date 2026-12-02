#pragma once

#include <cstddef>

namespace itest::workload
{

// The thread churn workload: threads one after the other, each allocating at
// one call site, under a soft descriptor limit of 64. Whatever a thread leaves
// behind stays on the descriptor table: a profiler that keeps a descriptor per
// thread for the threads that have exited reaches the limit after a few dozen
// threads, and from then on the process cannot open a file and its unwinder
// cannot read a stack, so allocations lose their trace. The profiler-aware main
// checks the run's mode first and reports the retained block's trace.
constexpr size_t kChurnThreads = 200;
constexpr size_t kChurnAllocations = 256;
constexpr size_t kChurnBlockSize = 64;

int RunThreadChurn();

// The first block of the first thread. Every block of the workload shares its
// stack, and it stays live through the final flush. Null before the run.
void* RetainedChurnBlock();

} // namespace itest::workload
