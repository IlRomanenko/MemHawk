#include "itest_support.h"
#include "workloads/fork_busy.h"

#include <string_view>
#include <unistd.h>

int main(int argc, char* argv[])
{
    itest::Init("contract_fork_busy");
    if (argc == 2 && std::string_view(argv[1]) == "--child")
    {
        return itest::workload::RunForkBusyExecChild();
    }
    itest::RestoreAllocatorForExec();
    itest::workload::ForkBusyOptions options;
    options.execEnvironment = environ;
    return itest::workload::RunForkBusy(options);
}
