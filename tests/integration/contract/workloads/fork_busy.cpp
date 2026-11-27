#include "fork_busy.h"

#include "direct_block.h"
#include "itest_support.h"

#include <sys/wait.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <latch>
#include <thread>
#include <unistd.h>

namespace itest::workload
{
namespace
{

constexpr size_t kWorkerCount = 4;
constexpr size_t kForkCount = 200;
constexpr size_t kParentBlockCount = 25;
constexpr size_t kParentBaseSize = 301;
constexpr size_t kChildBlockSize = 1207;
constexpr size_t kWorkerBaseSize = 157;
constexpr size_t kWorkerSizeRange = 97;
constexpr unsigned char kChildPattern = 0xC7;
constexpr unsigned char kChildWriteMask = 0xFF;
constexpr unsigned char kWorkerPattern = 0x1D;
constexpr int kExecChildStatus = 17;
constexpr unsigned int kChildWatchdogSeconds = 5;

using ParentBlocks = std::array<void*, kParentBlockCount>;

void FreeTracked(void* ptr)
{
    Blocks().Forget(ptr);
    std::free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
}

[[noreturn]] void RunForkChild(const ParentBlocks& blocks, size_t path, char* const* execEnvironment)
{
    alarm(kChildWatchdogSeconds);
    // The parent ledger is owned solely by the forking thread.
    Blocks().CheckAll();
    auto childBlock = DirectBlock::Make(kChildBlockSize, kChildPattern);
    ICHECK(childBlock.Release(), "the fork child could not allocate and check its block");
    constexpr size_t kFreedByChild = kParentBlockCount / 5;
    for (size_t i = 0; i < kFreedByChild; ++i)
    {
        Blocks().Forget(blocks[i]);
        // The parent must retain its pattern even on allocators whose free
        // leaves the payload untouched.
        auto* bytes = static_cast<volatile unsigned char*>(blocks[i]);
        bytes[0] = static_cast<unsigned char>(bytes[0] ^ kChildWriteMask);
        std::free(blocks[i]); // NOLINT(cppcoreguidelines-no-malloc)
    }
    ICHECK(Blocks().Count() == kParentBlockCount - kFreedByChild, "the child freed the wrong set of blocks");

    if (path == 0)
    {
        std::exit(EXIT_SUCCESS);
    }
    if (path == 1)
    {
        _exit(EXIT_SUCCESS);
    }
    char executable[] = "/proc/self/exe";
    char childSwitch[] = "--child";
    char* const args[] = {executable, childSwitch, nullptr};
    execve(executable, args, execEnvironment);
    FailInLibrary("fork_busy: execve of /proc/self/exe failed\n");
}

void WaitForChild(pid_t child, int expectedStatus)
{
    int status = 0;
    pid_t waited = 0;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited != child || !WIFEXITED(status) || WEXITSTATUS(status) != expectedStatus)
    {
        FailFormatted(__FILE__, __LINE__, "fork child did not exit with status %d (wait status %d)", expectedStatus,
                      status);
    }
}

} // namespace

int RunForkBusyExecChild()
{
    auto block = DirectBlock::Make(kChildBlockSize, kChildPattern);
    ICHECK(block.Release(), "the exec child could not allocate and check its block");
    return kExecChildStatus;
}

int RunForkBusy(char* const* execEnvironment)
{
    ParentBlocks blocks{};
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        const size_t size = kParentBaseSize + i;
        auto* volatile allocate = &std::malloc;
        blocks[i] = allocate(size);
        ICHECK(blocks[i] != nullptr, "the parent could not allocate a tracked block");
        Blocks().Track(blocks[i], size);
    }

    std::atomic<bool> stop{false};
    std::latch started(static_cast<std::ptrdiff_t>(kWorkerCount));
    std::array<std::thread, kWorkerCount> workers;
    for (size_t index = 0; index < workers.size(); ++index)
    {
        workers[index] = std::thread([index, &started, &stop] {
            size_t round = 0;
            do
            {
                auto block = DirectBlock::Make(kWorkerBaseSize + (index + round) % kWorkerSizeRange, kWorkerPattern);
                ICHECK(block.Release(), "an allocator worker lost its block pattern");
                if (round++ == 0)
                {
                    started.count_down();
                }
            } while (!stop.load(std::memory_order_acquire));
        });
    }

    started.wait();
    for (size_t round = 0; round < kForkCount; ++round)
    {
        constexpr size_t kChildPaths = 3;
        const size_t path = round % kChildPaths;
        const pid_t child = fork();
        ICHECK(child >= 0, "fork with busy allocator threads failed");
        if (child == 0)
        {
            RunForkChild(blocks, path, execEnvironment);
        }
        WaitForChild(child, path == kChildPaths - 1 ? kExecChildStatus : EXIT_SUCCESS);
        ICHECK(Blocks().Count() == kParentBlockCount, "a child changed the parent's ledger");
        Blocks().CheckAll();
    }

    stop.store(true, std::memory_order_release);
    for (auto& worker : workers)
    {
        worker.join();
    }
    for (void* block : blocks)
    {
        FreeTracked(block);
    }
    ICHECK(Blocks().Count() == 0, "the fork busy workload left tracked blocks behind");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
