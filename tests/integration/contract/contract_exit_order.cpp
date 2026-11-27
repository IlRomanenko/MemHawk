#include "itest_support.h"
#include "workloads/exit_order.h"

#include <string_view>

int main(int argc, char* argv[])
{
    itest::Init("contract_exit_order");
    return itest::workload::RunExitOrder(argc == 2 && std::string_view(argv[1]) == "exit");
}
