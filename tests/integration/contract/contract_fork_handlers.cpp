#include "itest_support.h"
#include "workloads/fork_handlers.h"

int main()
{
    itest::Init("contract_fork_handlers");
    return itest::workload::RunForkHandlers();
}
