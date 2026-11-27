#pragma once

namespace itest::workload
{

// The thread hand-off workload: blocks handed from one thread to another
// through a static ring, blocks that outlive their thread, thread_local
// destructors that allocate and free while the thread is torn down, a
// detached thread racing the main thread's checks, and a thread-specific-data
// destructor. The profiler-aware main checks the run's mode first.
int RunThreadsHandoff();

} // namespace itest::workload
