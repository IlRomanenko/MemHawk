#include "../contract/workloads/tls_plugin.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_tls_plugin");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunTlsPlugin();
}
