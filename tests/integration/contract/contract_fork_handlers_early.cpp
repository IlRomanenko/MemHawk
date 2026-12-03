#include "itest_support.h"
#include "workloads/fork_handlers_early.h"

int main()
{
    itest::Init("contract_fork_handlers_early");
    return itest::workload::RunEarlyForkHandlers();
}
