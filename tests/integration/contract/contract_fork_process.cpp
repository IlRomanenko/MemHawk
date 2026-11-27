#include "itest_support.h"
#include "workloads/fork_process.h"

int main()
{
    itest::Init("contract_fork_process");
    return itest::workload::RunForkProcess();
}
