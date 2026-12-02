#include "../contract/workloads/pvalloc_zero.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_pvalloc_zero");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunPvallocZero();
}
