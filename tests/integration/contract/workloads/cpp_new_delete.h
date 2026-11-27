#pragma once

namespace itest::workload
{

// The C++ allocation forms workload: every operator new/delete flavour
// against the ledger, the throwing and the oversized cases included, plus the
// standard library's own allocations on top of them. The profiler-aware main
// checks the run's mode first.
int RunCppNewDelete();
int RunCppNewHandler();

} // namespace itest::workload
