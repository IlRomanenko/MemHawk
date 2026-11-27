#include "itest_support.h"

#include <sys/wait.h>

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

int main()
{
    itest::Init("itest_profile_fork_child");
    itest::CheckMode(itest::Mode::Preload);

    const pid_t child = fork();
    ICHECK(child >= 0, "fork failed");
    if (child == 0)
    {
        constexpr unsigned int kWatchdogSeconds = 5;
        constexpr size_t kLiveBytes = size_t{1} << 20U;
        alarm(kWatchdogSeconds);
        auto* volatile allocate = &std::malloc;
        void* block = allocate(kLiveBytes);
        ICHECK(block != nullptr, "the child allocation failed");
        itest::Blocks().Track(block, kLiveBytes);
        itest::Blocks().Check(block);
        const auto trace = itest::HeaderOf(block).traceId;
        std::printf("FORK_CHILD %jd %" PRIu32 "\n", static_cast<intmax_t>(getpid()), trace);
        std::exit(EXIT_SUCCESS);
    }

    int status = 0;
    pid_t waited = 0;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    const bool childSucceeded = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
    ICHECK(childSucceeded, "the child did not exit successfully");
    return EXIT_SUCCESS;
}
