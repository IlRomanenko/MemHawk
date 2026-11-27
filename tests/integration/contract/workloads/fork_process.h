#pragma once

namespace itest::workload
{

// The fork workload: the parent forks, the child fills and drains a
// four-million-element list, and the parent asserts that the child exited
// normally with status 0 and re-checks its neighbour blocks. The
// profiler-aware main checks the run's mode first.
int RunForkProcess();

} // namespace itest::workload
