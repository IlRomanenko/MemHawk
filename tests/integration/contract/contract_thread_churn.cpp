#include "itest_support.h"
#include "workloads/thread_churn.h"

int main()
{
    itest::Init("contract_thread_churn");
    return itest::workload::RunThreadChurn();
}
