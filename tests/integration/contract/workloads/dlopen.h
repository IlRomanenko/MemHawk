#pragma once

namespace itest::workload
{

// The dlopen/dlsym workload: a plugin is loaded (its constructor allocates
// inside the loader), used from several threads, looked up with dlsym, refused
// when it does not resolve its symbols and closed again, with thirty tracked
// neighbour blocks around the whole sequence. The plugin paths come from the
// environment. The profiler-aware main checks the run's mode first.
int RunDlopen();

} // namespace itest::workload
