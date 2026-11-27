#include "exit_order.h"

#include "itest_support.h"
#include "neighbours.h"

#include <cstdlib>

namespace itest::workload
{

int RunExitOrder(bool callExit)
{
    ICHECK(ExitOrderLibraryReady(), "the needed library did not initialize its startup block");
    neighbours::Allocate();
    neighbours::CheckAllAndFree();
    ICHECK(Blocks().Count() == 0, "the exit-order workload left tracked blocks behind");
    if (callExit)
    {
        std::exit(EXIT_SUCCESS);
    }
    return EXIT_SUCCESS;
}

} // namespace itest::workload
