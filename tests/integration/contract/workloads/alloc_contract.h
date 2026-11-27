#pragma once

namespace itest::workload
{

// The allocator contract workload: sizes, calloc, realloc, the aligned
// families and the documented rejections, on whatever allocator the process
// actually uses. The profiler-aware main checks the run's mode first.
int RunAllocContract();

} // namespace itest::workload
