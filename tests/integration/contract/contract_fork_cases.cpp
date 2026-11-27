#include "itest_support.h"
#include "workloads/fork_cases.h"

int main(int argc, char* argv[])
{
    itest::Init("contract_fork_cases");

    if (argc > 1 && std::strcmp(argv[1], "--child") == 0)
    {
        return itest::workload::RunForkChild();
    }

    itest::RestoreAllocatorForExec();
    itest::workload::ForkCaseOptions options;
    options.programName = argv[0];
    return itest::workload::RunForkCases(options);
}
