#include "../contract/workloads/dl_iter_phdr.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_dl_iter_phdr");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunDlIterPhdr();
}
