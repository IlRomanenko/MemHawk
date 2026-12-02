#include "fork_handlers.h"

#include "direct_block.h"
#include "itest_support.h"
#include "neighbours.h"

#include <sys/wait.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <unistd.h>

namespace itest::workload
{

int RunForkHandlers()
{
    constexpr unsigned int kRounds = 50;
    constexpr size_t kChildBlockSize = 129;
    constexpr uint8_t kChildPattern = 0xD2;
    ICHECK(CheckForkHandlerCounts(0, 0, 0), "the starter fork-handler counts are wrong");
    neighbours::Allocate();

    for (unsigned int round = 0; round < kRounds; ++round)
    {
        const pid_t child = fork();
        ICHECK(child >= 0, "fork failed");
        if (child == 0)
        {
            ICHECK(CheckForkHandlerCounts(round + 1, round, 1), "the child handler did not release the block");
            Blocks().CheckAll();
            auto block = DirectBlock::Make(kChildBlockSize, kChildPattern);
            ICHECK(block.Release(), "the child block did not preserve its pattern");
            if (round % 2 == 0)
            {
                std::exit(EXIT_SUCCESS);
            }
            _exit(EXIT_SUCCESS);
        }

        int status = 0;
        pid_t waited = 0;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        const bool childSucceeded = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
        ICHECK(childSucceeded, "the fork child failed");
        ICHECK(CheckForkHandlerCounts(round + 1, round + 1, 0), "the parent handler did not release the block");
        Blocks().CheckAll();
    }

    neighbours::CheckAllAndFree();
    ICHECK(Blocks().Count() == 0, "the fork handlers workload left tracked blocks behind");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
