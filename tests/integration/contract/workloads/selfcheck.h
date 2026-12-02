#pragma once

#include <string_view>

namespace itest::workload
{

// Runs a mistake in a forked child and judges how the child ended.
// mistake: what the child does; it returns only if nothing stopped it.
// expectedSignal: the signal that must have killed the child.
// expectedDiagnostic: text that must be in what the child wrote to stderr, or empty.
// Prints "<marker>: the child died from signal N" and returns 0 only when the child was
// killed by expectedSignal and, when it is non-empty, the child's stderr holds
// that text. Otherwise prints "<marker>: " and why, and returns 1.
//
// A control passes on that line and on nothing else: a child that returns from
// the mistake, one that dies from another signal, one whose diagnostic is
// missing, and a setup error each print their own line, which starts with the
// marker and never with the pass line. A process cannot prove its own death
// to ctest, so the parent is the one that speaks. The helper allocates
// nothing: besides the ledger's Fail-style output it uses only fork, pipe2,
// dup2, waitpid, alarm, _exit, read and close, and the child's stderr comes
// back through the pipe into a fixed buffer.
int JudgeMistake(void (*mistake)(), int expectedSignal, std::string_view expectedDiagnostic, const char* marker);

// The selfcheck controls that hold for every allocator: `pattern` must make
// the ledger print its FAIL line, `perturb` verifies MALLOC_PERTURB_'s fill,
// `core_limit` verifies the core dump limit Init sets, and `double_free` must
// abort: it is judged in a forked child by JudgeMistake, the same way in both
// suites. The neutral main has no mode; the profiler-aware main checks the
// run's mode first. Any other case name prints the unknown-case message and
// returns 2.
int RunSelfcheck(std::string_view caseName);

} // namespace itest::workload
