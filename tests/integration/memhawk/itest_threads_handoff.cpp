#include "../contract/workloads/threads_handoff.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_threads_handoff");
    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    // The workload's key-destructor case (its case six) exists for the
    // profiler: glibc runs a thread's TLS destructors first - the profiler's
    // thread finalizer among them, which reclaims the exiting thread's
    // tracker - and the thread-specific-data destructors in a pass after
    // that, so the key destructor is the only test code that runs while the
    // profiler records into its exiting-thread tracker, with blocks of its
    // own.
    return itest::workload::RunThreadsHandoff();
}
