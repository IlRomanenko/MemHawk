#include "../contract/workloads/cpp_new_delete.h"
#include "itest_support.h"

#include <string_view>

int main(int argc, char** argv)
{
    itest::Init("itest_cpp_new_delete");
    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    if (argc == 2 && std::string_view(argv[1]) == "--new-handler")
    {
        return itest::workload::RunCppNewHandler();
    }
    return itest::workload::RunCppNewDelete();
}
