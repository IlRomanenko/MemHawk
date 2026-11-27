#include "itest_support.h"
#include "../contract/workloads/alloc_contract.h"

int main()
{
    itest::Init("itest_linked_binary");
    // linked usage: the profiler is a link-time dependency, no LD_PRELOAD, so
    // the C++ runtime's constructors run before the profiler's and its early
    // allocations take the profiler's pre-init path
    itest::CheckMode(itest::Mode::Linked);
    return itest::workload::RunAllocContract();
}
