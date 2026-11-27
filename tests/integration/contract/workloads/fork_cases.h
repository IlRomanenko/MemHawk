#pragma once

namespace itest::workload
{

// The fork, exec, spawn and atfork-handler workload: a plain fork whose child
// frees one parent block and allocates fresh ones, a fork plus execv of the
// binary itself, system/popen, atfork handlers that allocate and free, and
// three more fork children that allocate right after their fork, with idle
// threads and fifty tracked blocks alive across every fork. The children's
// options, output directory and the parent's profile path come in through
// ForkCaseOptions; the profiler-aware main reads them from the environment.
struct ForkCaseOptions
{
    // The children's full MEMHAWK_OPTS; null: the children inherit the environment.
    const char* childMemhawkOpts = nullptr;
    // The directory the children's profiles go to; null: not checked.
    const char* childOut = nullptr;
    // The parent's profile path; null: not checked.
    const char* parentProfile = nullptr;
    // What the exec'ed child gets as argv[0]; null: "/proc/self/exe".
    const char* programName = nullptr;
};

int RunForkCases(const ForkCaseOptions& options);

int RunForkChild(); // what the exec'ed child runs

} // namespace itest::workload
