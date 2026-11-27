#include "itest_support.h"
#include "workloads/libc_allocators.h"

int main()
{
    itest::Init("contract_libc_allocators");
    return itest::workload::RunLibcAllocators();
}
