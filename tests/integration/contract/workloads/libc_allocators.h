#pragma once

namespace itest::workload
{

// The libc allocators workload: libc functions that allocate internally
// (strdup, getline, glob, realpath, ...), with ten tracked neighbour blocks
// around every allocation. The profiler-aware main checks the run's mode
// first.
int RunLibcAllocators();

} // namespace itest::workload
