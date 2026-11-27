#include "itest_support.h"
#include "workloads/exit_call.h"

int main()
{
    itest::Init("contract_exit_call");
    return itest::workload::RunExitCall();
}
