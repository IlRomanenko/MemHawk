#include "itest_support.h"
#include "workloads/dlopen.h"

int main()
{
    itest::Init("contract_dlopen");
    return itest::workload::RunDlopen();
}
