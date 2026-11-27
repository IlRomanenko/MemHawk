#include "itest_support.h"
#include "../contract/workloads/dlopen.h"

int main()
{
    itest::Init("itest_dlopen");
    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunDlopen();
}
