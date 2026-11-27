#include "../contract/workloads/fork_handlers.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_fork_handlers");
    itest::CheckMode(itest::Mode::Preload);
    return itest::workload::RunForkHandlers();
}
