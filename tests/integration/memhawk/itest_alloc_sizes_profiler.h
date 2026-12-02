#pragma once

namespace itest::workload
{

// The profiler-only part of the allocation-size workload: the ELF preinit
// hook, the overflow checks that hold for glibc and MemHawk alone, and the
// overflowing realloc of the hook's own allocation after initialization. The
// caller reports the hook's verdict first (ReportBootstrapFailure), then runs
// the shared RunAllocSizes(), then the rest (RunAllocSizesProfiler): when the
// hook and the shared body both fail, the hook's message is the one printed,
// as it was before the split.

// Prints the preinit hook's failure and returns EXIT_FAILURE when one of its
// overflow checks failed; EXIT_SUCCESS otherwise.
int ReportBootstrapFailure();

int RunAllocSizesProfiler();

} // namespace itest::workload
