#include "itest_support.h"
#include "../contract/workloads/dl_iter_phdr.h"

int main()
{
    itest::Init("itest_dl_iter_phdr");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunDlIterPhdr();
}
