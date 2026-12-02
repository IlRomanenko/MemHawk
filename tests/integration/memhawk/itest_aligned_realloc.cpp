#include "../contract/workloads/aligned_realloc.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_aligned_realloc");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunAlignedRealloc();
}
