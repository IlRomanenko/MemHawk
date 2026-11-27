#include "itest_support.h"
#include "workloads/pvalloc_zero.h"

int main()
{
    itest::Init("contract_pvalloc_zero");
    return itest::workload::RunPvallocZero();
}
