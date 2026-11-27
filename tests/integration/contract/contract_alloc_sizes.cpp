#include "itest_support.h"
#include "workloads/alloc_sizes.h"

int main()
{
    itest::Init("contract_alloc_sizes");
    return itest::workload::RunAllocSizes();
}
