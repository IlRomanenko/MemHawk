#include "itest_support.h"
#include "workloads/dlopen_threads.h"

int main()
{
    itest::Init("contract_dlopen_threads");
    return itest::workload::RunDlopenThreads();
}
