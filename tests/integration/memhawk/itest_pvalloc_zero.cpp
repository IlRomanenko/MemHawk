#include "itest_support.h"
#include "../contract/workloads/pvalloc_zero.h"

int main()
{
    itest::Init("itest_pvalloc_zero");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunPvallocZero();
}
