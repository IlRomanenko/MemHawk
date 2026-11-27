#include "itest_support.h"
#include "workloads/rapid_threads.h"

int main()
{
    itest::Init("contract_rapid_threads");
    return itest::workload::RunRapidThreads();
}
