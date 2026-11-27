#include "itest_support.h"
#include "workloads/dl_iter_phdr.h"

int main()
{
    itest::Init("contract_dl_iter_phdr");
    return itest::workload::RunDlIterPhdr();
}
