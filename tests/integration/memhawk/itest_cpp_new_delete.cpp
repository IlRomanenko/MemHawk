#include "itest_support.h"
#include "../contract/workloads/cpp_new_delete.h"

int main()
{
    itest::Init("itest_cpp_new_delete");
    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunCppNewDelete();
}
