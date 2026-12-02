#pragma once

namespace itest::workload
{

// The libc allocators workload: libc functions that allocate internally
// (strdup, getline, glob, realpath, ...), with ten tracked neighbour blocks
// live for the whole run and re-checked after every call. They are not placed
// next to the libc allocations: an overflow of a libc buffer is seen only by
// the profiler suite's guard variant. The profiler-aware main checks the run's
// mode first.
int RunLibcAllocators();

} // namespace itest::workload
