#include "../contract/workloads/exit_order.h"
#include "itest_support.h"

#include <string_view>

int main(int argc, char* argv[])
{
    itest::Init("itest_exit_order");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunExitOrder(argc == 2 && std::string_view(argv[1]) == "exit");
}
