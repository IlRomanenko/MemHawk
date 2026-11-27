#pragma once

namespace itest::workload
{

// Eight detached threads allocate and clear lists, then the run ends with a
// direct exit(): function-scope destructors do not run, and the profiler
// finalizes through its library destructor. The profiler-aware main checks
// the run's mode first.
int RunExitCall();

} // namespace itest::workload
