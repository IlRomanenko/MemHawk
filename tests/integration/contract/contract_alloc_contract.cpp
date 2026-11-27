#include "itest_support.h"
#include "workloads/alloc_contract.h"

int main()
{
    itest::Init("contract_alloc_contract");
    return itest::workload::RunAllocContract();
}
