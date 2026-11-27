#include "itest_support.h"
#include "workloads/threads_handoff.h"

int main()
{
    itest::Init("contract_threads_handoff");
    return itest::workload::RunThreadsHandoff();
}
