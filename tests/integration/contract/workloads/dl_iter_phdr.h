#pragma once

namespace itest::workload
{

// The loader-lock workload: eight threads call dl_iterate_phdr 100000 times
// each, allocating inside the callback. The profiler-aware main checks the
// run's mode first.
int RunDlIterPhdr();

} // namespace itest::workload
