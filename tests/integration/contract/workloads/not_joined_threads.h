#pragma once

namespace itest::workload
{

// Eight detached threads that are never joined: the run checks its neighbour
// blocks and returns while they are still running. The profiler-aware main
// checks the run's mode first.
int RunNotJoinedThreads();

} // namespace itest::workload
