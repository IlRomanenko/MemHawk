#include "itest_support.h"
#include "workloads/not_joined_threads.h"

int main()
{
    itest::Init("contract_not_joined_threads");
    return itest::workload::RunNotJoinedThreads();
}
