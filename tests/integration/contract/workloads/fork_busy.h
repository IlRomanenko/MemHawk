#pragma once

namespace itest::workload
{

// What the fork_busy workload needs from its entry point.
struct ForkBusyOptions
{
    // The environment the exec'd children get: the parent's without its
    // MEMHAWK_OPTS, plus the children's own, so that each exec'd child writes
    // its profile into a directory of its own. The profiler-aware main builds
    // it; the neutral main passes the parent's environment.
    char* const* execEnvironment = nullptr;
    // The directory the exec'd children's profiles go to; null: the directory
    // is neither emptied nor checked.
    const char* childOut = nullptr;
};

int RunForkBusy(const ForkBusyOptions& options);
int RunForkBusyExecChild();

} // namespace itest::workload
