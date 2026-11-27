#pragma once

namespace itest::workload
{

// 250 iterations of 32 joined threads each, stressing the tracker ID pool
// under high churn. The profiler-aware main checks the run's mode first.
int RunRapidThreads();

} // namespace itest::workload
