// A child that forks without exec'ing writes no profile: after the fork it
// has no tracking worker thread, so nothing flushes what it records, and the
// parent's profile is left as it was. Children that exec are covered by
// fork_cases and fork_busy.
#include "itest_support.h"

#include <sys/wait.h>

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

namespace
{

// The size of the block both processes allocate; the parent's row in the
// summary names it.
constexpr size_t kBlockBytes = size_t{1} << 20U;
constexpr unsigned int kWatchdogSeconds = 5;

// The child: it allocates, resizes and frees a block of its own and frees the
// block it inherited from the parent, then leaves through exit(), which also
// runs the profiler's shutdown in the child. Whether the child tracks its
// blocks is not part of the contract; what it leaves behind is.
void RunChild(void* inherited)
{
    alarm(kWatchdogSeconds);
    auto* volatile allocate = &std::malloc;
    auto* volatile resize = &std::realloc;
    auto* volatile release = &std::free;
    void* block = allocate(kBlockBytes);
    ICHECK(block != nullptr, "the child's allocation failed");
    void* grown = resize(block, 2 * kBlockBytes);
    ICHECK(grown != nullptr, "realloc of the child's block failed");
    release(grown);
    release(inherited);
    std::printf("FORK_CHILD %" PRIdMAX "\n", static_cast<intmax_t>(getpid()));
    std::exit(EXIT_SUCCESS);
}

} // namespace

int main()
{
    itest::Init("itest_profile_fork_child");
    itest::CheckMode(itest::Mode::Preload);

    auto* volatile allocate = &std::malloc;
    void* block = allocate(kBlockBytes);
    ICHECK(block != nullptr, "the parent's allocation failed");
    itest::Blocks().Track(block, kBlockBytes);
    itest::Blocks().Check(block);
    const auto trace = itest::HeaderOf(block).traceId;
    std::printf("PARENT %" PRIdMAX " %" PRIu32 "\n", static_cast<intmax_t>(getpid()), trace);
    // The child inherits the stream: what was printed here belongs to the parent.
    std::fflush(stdout);

    const pid_t child = fork();
    ICHECK(child >= 0, "fork failed");
    if (child == 0)
    {
        RunChild(block);
    }

    int status = 0;
    pid_t waited = 0;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    const bool childSucceeded = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
    ICHECK(childSucceeded, "the child did not exit successfully");
    // The child freed its copy of the block: the parent's must be untouched.
    itest::Blocks().Check(block);
    return EXIT_SUCCESS;
}
