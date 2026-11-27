#include "itest_support.h"
#include "workloads/tls_plugin.h"

int main()
{
    itest::Init("contract_tls_plugin");
    return itest::workload::RunTlsPlugin();
}
