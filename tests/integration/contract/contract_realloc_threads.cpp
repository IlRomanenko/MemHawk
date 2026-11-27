#include "itest_support.h"
#include "workloads/realloc_threads.h"

int main()
{
    itest::Init("contract_realloc_threads");
    return itest::workload::RunReallocThreads();
}
