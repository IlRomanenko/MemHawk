#include "fork_handlers_early.h"

#include "direct_block.h"
#include "itest_support.h"

#include <sys/wait.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <pthread.h>
#include <unistd.h>

namespace itest::workload
{
namespace
{

constexpr size_t kBlockSize = 64;
constexpr uint8_t kPattern = 0xB6;

constinit DirectBlock g_block;
unsigned int g_prepares = 0;
unsigned int g_parents = 0;
unsigned int g_children = 0;

void Prepare()
{
    g_block = DirectBlock::Make(kBlockSize, kPattern);
    if (g_block.data == nullptr)
    {
        FailInLibrary("fork_handlers_early: prepare allocation failed\n");
    }
    ++g_prepares;
}

void Parent()
{
    ++g_parents;
}

void Child()
{
    ++g_children;
}

void RegisterHandlers()
{
    if (pthread_atfork(Prepare, Parent, Child) != 0)
    {
        FailInLibrary("fork_handlers_early: pthread_atfork failed\n");
    }
}

// Register before shared library constructors and libstdc++'s startup malloc.
[[gnu::used, gnu::section(".preinit_array")]] void (*const registerHandlersEarly)() = RegisterHandlers;

} // namespace

int RunEarlyForkHandlers()
{
    ICHECK(g_prepares == 0 && g_parents == 0 && g_children == 0, "a fork handler ran before the test");

    // Prime the forking thread's small allocation cache, then fork without
    // making any other heap calls from this thread.
    auto warm = DirectBlock::Make(kBlockSize, kPattern);
    ICHECK(warm.Release(), "could not warm the allocation size used by prepare");

    const pid_t child = fork();
    if (child == 0)
    {
        const bool ok = g_prepares == 1 && g_parents == 0 && g_children == 1 && g_block.Check();
        _exit(ok ? EXIT_SUCCESS : EXIT_FAILURE);
    }
    ICHECK(child > 0, "fork failed");
    ICHECK(g_prepares == 1 && g_parents == 1 && g_children == 0, "wrong handler counts in the parent");
    ICHECK(g_block.Release(), "the prepare allocation did not preserve its pattern in the parent");

    int status = 0;
    pid_t waited = 0;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    ICHECK(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS,
           "wrong handler counts or block contents in the child");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
