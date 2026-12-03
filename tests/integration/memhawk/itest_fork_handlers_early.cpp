#include "../contract/workloads/fork_handlers_early.h"
#include "itest_support.h"

int main()
{
    itest::Init("itest_fork_handlers_early");
    itest::CheckMode(itest::Mode::Preload);
    return itest::workload::RunEarlyForkHandlers();
}
