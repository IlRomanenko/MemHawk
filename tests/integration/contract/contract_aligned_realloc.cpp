#include "itest_support.h"
#include "workloads/aligned_realloc.h"

int main()
{
    itest::Init("contract_aligned_realloc");
    return itest::workload::RunAlignedRealloc();
}
