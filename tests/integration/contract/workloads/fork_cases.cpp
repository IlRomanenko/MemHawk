// Fork, exec, spawn and atfork-handler workload.
//
// Drives every process-boundary path the profiler must survive: a plain fork
// whose child frees one parent block and allocates fresh ones, a fork plus
// execv of this binary itself as a tracked child, system/popen (both spawn
// through posix_spawn), the test's own atfork handlers that allocate and
// free around a fork, and three more fork children that allocate right after
// the fork. Three idle threads blocked on a condition variable and fifty
// tracked blocks stay alive across every fork.
//
// The profiler registers its atfork handlers in its constructor, before main.
// glibc runs prepare handlers in reverse registration order and parent and
// child handlers in registration order, so this test's prepare handler
// allocates before the profiler takes its locks, and its parent and child
// handlers allocate after the profiler released them.
//
// The profiler registration supplies a fresh directory for child profiles.
// The parent checks its profile prefix across the forks. The children that
// exec write separate profiles, named by program and PID.

#include "fork_cases.h"

#include "child_profiles.h"
#include "itest_support.h"

#include <sys/types.h>
#include <sys/wait.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <pthread.h>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace itest::workload
{
namespace
{

// The workload's fixed shape: fifty parent blocks across every fork, twenty
// fresh blocks in each exec'd or fork child, thirty in the first fork's
// child, sixteen per atfork handler, three idle threads, three extra forks.
constexpr size_t kSetupBlocks = 50;
constexpr size_t kChildBlocks = 20;
constexpr size_t kFirstForkChildBlocks = 30;
constexpr size_t kHandlerBlocks = 16;
constexpr size_t kIdleThreads = 3;
constexpr size_t kExtraForks = 3;

// The alarm every child arms first: a hang in a child must end as a signal
// death that the parent reports, not as the 30 s ctest timeout.
constexpr unsigned int kChildAlarmSeconds = 5;

using SetupBlocks = std::array<void*, kSetupBlocks>;
using ChildBlocks = std::array<void*, kChildBlocks>;

// ---- tracked allocation helpers: the ledger holds the pattern and the
// ---- profiler's header for every block of this workload

void* MallocTracked(size_t size)
{
    void* ptr = malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(ptr != nullptr, "malloc for a tracked block returned nullptr");
    itest::Blocks().Track(ptr, size);
    return ptr;
}

void FreeTracked(void* ptr)
{
    itest::Blocks().Check(ptr);
    itest::Blocks().Forget(ptr);
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
}

void AllocateChildBlocks(ChildBlocks& blocks)
{
    for (size_t i = 0; i < kChildBlocks; i++)
    {
        blocks[i] = MallocTracked(48U + i * 8U);
    }
}

// ---- child plumbing

void ArmChildAlarm()
{
    alarm(kChildAlarmSeconds);
}

// A fork child returns nowhere: the parent's atexit and destructor chain
// must not run in the child's copy of the process.
[[noreturn]] void ExitChild()
{
    _exit(0);
}

pid_t ForkOrDie()
{
    const pid_t pid = fork();
    if (pid == -1)
    {
        itest::FailFormatted(__FILE__, __LINE__, "fork failed: errno %d", errno);
    }
    return pid;
}

void WaitForChild(pid_t pid)
{
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(pid, &status, 0);
    } while (waited == -1 && errno == EINTR);
    if (waited == -1)
    {
        itest::FailFormatted(__FILE__, __LINE__, "waitpid for the child %d failed: errno %d", static_cast<int>(pid),
                             errno);
    }
    if (WIFSIGNALED(status))
    {
        // the child hung and died on the alarm it armed
        itest::FailFormatted(__FILE__, __LINE__, "child %d exited on signal %d", static_cast<int>(pid),
                             WTERMSIG(status));
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        itest::FailFormatted(__FILE__, __LINE__, "child %d did not exit 0 (exited: %d, signaled: %d)",
                             static_cast<int>(pid), WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                             WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }
}

// ---- the profiles from the three subprocesses that exec

// The exec'd test binary and the shells launched by system() and popen()
// each start their own profiler instance.
constexpr size_t kMinChildProfiles = 3;
constexpr size_t kPathCapacity = child_profiles::kPathCapacity;
// What the parent's profile can hold between its construction and the end of
// the forks: the process info with its modules, and at most a periodic dump.
constexpr size_t kParentProfileCapacity = size_t{64} << 10U;

// True when path lies inside dir. Trailing slashes of dir do not count.
bool PathIsInside(std::string_view dir, std::string_view path)
{
    size_t dirLen = dir.size();
    while (dirLen > 0 && dir[dirLen - 1] == '/')
    {
        dirLen--;
    }
    return path.starts_with(dir.substr(0, dirLen)) && path.size() > dirLen && path[dirLen] == '/';
}

// Every profile must contain its startup frames. Require a later snapshot
// from the exec'd test binary. Some shells exit via _exit(), bypassing shutdown.
void CheckChildProfiles(const char* dir, std::string_view execProgram)
{
    const bool expectExecProfile = !execProgram.empty();
    DIR* const handle = opendir(dir);
    ICHECK(handle != nullptr, "opendir of the children's profile directory failed after the forks");
    size_t profiles = 0;
    bool execProfile = false;
    for (;;)
    {
        errno = 0;
        const dirent* entry = readdir(handle);
        if (entry == nullptr)
        {
            break;
        }
        const size_t nameLen = std::strlen(entry->d_name);
        const size_t suffixLen = sizeof(child_profiles::kSuffix) - 1;
        if (nameLen <= suffixLen || std::strcmp(entry->d_name + (nameLen - suffixLen), child_profiles::kSuffix) != 0)
        {
            continue;
        }
        char path[child_profiles::kPathCapacity];
        child_profiles::JoinPath(dir, entry->d_name, path);
        const int frames = child_profiles::CountFrames(path);
        if (frames < 0)
        {
            itest::FailFormatted(__FILE__, __LINE__, "the child profile %s is not a length-prefixed stream",
                                 entry->d_name);
        }
        const bool fromExec = expectExecProfile && child_profiles::IsProfileOf(entry->d_name, execProgram);
        const int minFrames = fromExec ? child_profiles::kMinSnapshotFrames : child_profiles::kStartupFrames;
        if (frames < minFrames)
        {
            itest::FailFormatted(__FILE__, __LINE__, "the child profile %s holds %d frames, expected at least %d",
                                 entry->d_name, frames, minFrames);
        }
        execProfile |= fromExec;
        profiles++;
    }
    ICHECK(errno == 0, "readdir of the children's profile directory failed");
    ICHECK(closedir(handle) == 0, "closedir of the children's profile directory failed");
    if (profiles < kMinChildProfiles)
    {
        itest::FailFormatted(__FILE__, __LINE__,
                             "the children's profile directory holds %zu profiles, expected at least %zu", profiles,
                             kMinChildProfiles);
    }
    if (expectExecProfile)
    {
        ICHECK(execProfile, "the children's profile directory holds no profile of the exec'd child");
    }
}

// ---- the idle threads: other threads of this process must be alive (but
// ---- parked) across every fork

// POSIX types with no destructor: a failing run leaves through itest::Fail()
// while the threads still wait here, and a static std::condition_variable
// would hang that exit in pthread_cond_destroy, which waits for its waiters.
pthread_mutex_t g_idleMt = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_idleCv = PTHREAD_COND_INITIALIZER;
bool g_idleStop = false;

void IdleThreadMain()
{
    // the mutex is released while waiting, so a fork never copies a held
    // lock into the child
    const int locked = pthread_mutex_lock(&g_idleMt);
    ICHECK(locked == 0, "pthread_mutex_lock failed in an idle thread");
    while (!g_idleStop)
    {
        const int waited = pthread_cond_wait(&g_idleCv, &g_idleMt);
        ICHECK(waited == 0, "pthread_cond_wait failed in an idle thread");
    }
    const int unlocked = pthread_mutex_unlock(&g_idleMt);
    ICHECK(unlocked == 0, "pthread_mutex_unlock failed in an idle thread");
}

void StartIdleThreads(std::array<std::thread, kIdleThreads>& idle)
{
    for (std::thread& worker : idle)
    {
        worker = std::thread(IdleThreadMain);
    }
}

void StopIdleThreads(std::array<std::thread, kIdleThreads>& idle)
{
    const int locked = pthread_mutex_lock(&g_idleMt);
    ICHECK(locked == 0, "pthread_mutex_lock failed while stopping the idle threads");
    g_idleStop = true;
    const int unlocked = pthread_mutex_unlock(&g_idleMt);
    ICHECK(unlocked == 0, "pthread_mutex_unlock failed while stopping the idle threads");
    const int signaled = pthread_cond_broadcast(&g_idleCv);
    ICHECK(signaled == 0, "pthread_cond_broadcast failed while stopping the idle threads");
    for (std::thread& worker : idle)
    {
        worker.join();
    }
}

// ---- case 1: a plain fork whose child frees one parent block and
// ---- allocates fresh ones

void ForkChildFreesParentBlockCase(SetupBlocks& blocks)
{
    const pid_t pid = ForkOrDie();
    if (pid == 0)
    {
        ArmChildAlarm();
        // the copy-on-write pages of the parent's block are intact in the
        // child: the ledger check verifies the pattern, then the child frees
        // the parent block in its own address space
        itest::Blocks().Check(blocks[0]);
        itest::Blocks().Forget(blocks[0]);
        free(blocks[0]); // NOLINT(cppcoreguidelines-no-malloc)
        for (size_t i = 0; i < kFirstForkChildBlocks; i++)
        {
            MallocTracked(24U + i * 8U);
        }
        ICHECK(itest::Blocks().Count() == (kSetupBlocks - 1U) + kFirstForkChildBlocks,
               "the fork child's ledger does not hold the inherited blocks plus its fresh ones");
        ExitChild();
    }
    WaitForChild(pid);
    // the child freed its copy; the parent now drops the same block, so its
    // ledger stays truthful about its own heap
    FreeTracked(blocks[0]);
    ICHECK(itest::Blocks().Count() == kSetupBlocks - 1U,
           "the ledger does not hold exactly the blocks the child left alone");
}

// ---- case 2: fork plus execv of this binary as a tracked child (the child
// ---- path of main)

void ForkExecCase(const ForkCaseOptions& options)
{
    // the exec'd image parses MEMHAWK_OPTS again in its constructor: it must
    // keep the child options, which send its profile into the children's
    // directory, or it opens the parent's profile file with truncation
    if (options.childMemhawkOpts != nullptr)
    {
        ICHECK(setenv("MEMHAWK_OPTS", options.childMemhawkOpts, 1) == 0, "setenv of MEMHAWK_OPTS failed");
    }

    const pid_t pid = ForkOrDie();
    if (pid == 0)
    {
        ArmChildAlarm();
        // the child's argv[0]: the name the parent was started with, or the
        // exec path itself when the caller gave none. execv's argv is
        // char* const and only read, but the name arrives const, so it is
        // copied first.
        char childName[kPathCapacity];
        const int nameLen = std::snprintf(childName, sizeof(childName), "%s",
                                          options.programName != nullptr ? options.programName : "/proc/self/exe");
        const bool nameFits = nameLen > 0 && static_cast<size_t>(nameLen) < sizeof(childName);
        ICHECK(nameFits, "the exec'd child's program name did not fit");
        char childSwitch[] = "--child";
        char* const args[] = {childName, childSwitch, nullptr};
        execv("/proc/self/exe", args);
        itest::FailFormatted(__FILE__, __LINE__, "execv of /proc/self/exe failed: errno %d", errno);
    }
    WaitForChild(pid);
}

// ---- case 3: system and popen, both of which spawn through posix_spawn,
// ---- with the spawned shell preloaded and tracked like every other child

void SpawnCase(const char* childOpts)
{
    if (childOpts != nullptr)
    {
        ICHECK(setenv("MEMHAWK_OPTS", childOpts, 1) == 0, "setenv of MEMHAWK_OPTS failed");
    }

    // the command processor is the point: system and popen spawn the shell
    // through posix_spawn, preloaded and tracked like every other child
    const int systemStatus = system("true"); // NOLINT(bugprone-command-processor,cert-env33-c)
    ICHECK(systemStatus == 0, "system(\"true\") did not exit 0");

    FILE* stream = popen("true", "r"); // NOLINT(bugprone-command-processor,cert-env33-c)
    ICHECK(stream != nullptr, "popen(\"true\", \"r\") failed");
    std::array<char, 64> line{};
    while (std::fgets(line.data(), static_cast<int>(line.size()), stream) != nullptr)
    {
        // `true` writes nothing; drain to EOF before closing
    }
    const int closeStatus = pclose(stream);
    ICHECK(closeStatus == 0, "pclose did not report exit 0");
}

// ---- case 4: the test's own atfork handlers, each of which allocates and
// ---- frees around the fork; they stay registered for case 5's forks too

std::atomic<unsigned> g_prepareRuns{0};
std::atomic<unsigned> g_parentRuns{0};
std::atomic<unsigned> g_childRuns{0};

void* HandlerMalloc(size_t size)
{
    // volatile function pointers: the handler's allocations must reach the
    // interposed allocator, and the optimizer must not fold the pairs away
    using MallocFn = void* (*)(size_t);
    const MallocFn volatile call = &std::malloc;
    return call(size);
}

void HandlerFree(void* ptr)
{
    using FreeFn = void (*)(void*);
    const FreeFn volatile call = &std::free;
    call(ptr);
}

void AllocFreeInHandler()
{
    std::array<void*, kHandlerBlocks> blocks{};
    for (size_t i = 0; i < kHandlerBlocks; i++)
    {
        blocks[i] = HandlerMalloc(24U + i * 8U);
        ICHECK(blocks[i] != nullptr, "malloc inside an atfork handler returned nullptr");
        static_cast<uint8_t*>(blocks[i])[0] = static_cast<uint8_t>(i);
    }
    for (size_t i = 0; i < kHandlerBlocks; i++)
    {
        ICHECK(static_cast<const uint8_t*>(blocks[i])[0] == static_cast<uint8_t>(i),
               "a block allocated inside an atfork handler lost its byte");
        HandlerFree(blocks[i]);
    }
}

void PrepareHandler()
{
    g_prepareRuns.fetch_add(1, std::memory_order_relaxed);
    AllocFreeInHandler();
}

void ParentHandler()
{
    g_parentRuns.fetch_add(1, std::memory_order_relaxed);
    AllocFreeInHandler();
}

void ChildHandler()
{
    g_childRuns.fetch_add(1, std::memory_order_relaxed);
    AllocFreeInHandler();
}

void AtforkHandlersCase()
{
    const int registered = pthread_atfork(PrepareHandler, ParentHandler, ChildHandler);
    ICHECK(registered == 0, "pthread_atfork failed");

    const pid_t pid = ForkOrDie();
    if (pid == 0)
    {
        ArmChildAlarm();
        ICHECK(g_childRuns.load(std::memory_order_relaxed) == 1,
               "the child atfork handler did not run in the fork child");
        ExitChild();
    }
    WaitForChild(pid);
    ICHECK(g_prepareRuns.load(std::memory_order_relaxed) == 1,
           "the prepare atfork handler did not run exactly once for the fork");
    ICHECK(g_parentRuns.load(std::memory_order_relaxed) == 1,
           "the parent atfork handler did not run exactly once for the fork");
}

// ---- case 5: three more forks whose children allocate right after the
// ---- fork, with the case-4 handlers still registered

void AllocatingForkChildrenCase(size_t forkIndex)
{
    const pid_t pid = ForkOrDie();
    if (pid == 0)
    {
        ArmChildAlarm();
        ICHECK(g_childRuns.load(std::memory_order_relaxed) == 1,
               "the child atfork handler did not run in the fork child");
        ChildBlocks fresh{};
        AllocateChildBlocks(fresh);
        ICHECK(itest::Blocks().Count() == (kSetupBlocks - 1U) + kChildBlocks,
               "the fork child's ledger does not hold the inherited blocks plus its fresh ones");
        ExitChild();
    }
    WaitForChild(pid);
    // this fork plus the case-4 fork, plus the forks before this one
    const unsigned expected = static_cast<unsigned>(forkIndex) + 2U;
    ICHECK(g_prepareRuns.load(std::memory_order_relaxed) == expected,
           "the prepare atfork handler did not run for every fork");
    ICHECK(g_parentRuns.load(std::memory_order_relaxed) == expected,
           "the parent atfork handler did not run for every fork");
}

} // namespace

// ---- the exec'd child: a fresh process image of this binary, preloaded and
// ---- tracked, twenty allocations of its own, then the full normal shutdown

int RunForkChild()
{
    ArmChildAlarm();

    ChildBlocks blocks{};
    AllocateChildBlocks(blocks);
    itest::Blocks().CheckAll();
    for (void* ptr : blocks)
    {
        FreeTracked(ptr);
    }
    ICHECK(itest::Blocks().Count() == 0, "the exec'd child did not free every block");
    return EXIT_SUCCESS;
}

int RunForkCases(const ForkCaseOptions& options)
{
    const char* const childOpts = options.childMemhawkOpts;

    // a copy of the directory: setenv() in the cases below may invalidate
    // what getenv() returned
    char childOut[kPathCapacity];
    const bool childOutChecked = options.childOut != nullptr;
    if (childOutChecked)
    {
        const int childOutLen = std::snprintf(childOut, sizeof(childOut), "%s", options.childOut);
        const bool childOutFits = childOutLen > 0 && static_cast<size_t>(childOutLen) < sizeof(childOut);
        ICHECK(childOutFits, "the children's profile directory path did not fit");
        // Keep the parent's profile out of the scan for child profiles.
        if (options.parentProfile != nullptr)
        {
            ICHECK(!PathIsInside(childOut, options.parentProfile),
                   "the parent's profile lies inside the children's profile directory");
        }
    }

    std::array<std::thread, kIdleThreads> idle{};
    StartIdleThreads(idle);

    SetupBlocks blocks{};
    for (size_t i = 0; i < kSetupBlocks; i++)
    {
        blocks[i] = MallocTracked(32U + i * 8U);
    }
    ICHECK(itest::Blocks().Count() == kSetupBlocks, "the ledger does not hold every setup block");

    // The parent's profile file exists since the profiler's constructor, and
    // the children of the next cases must never open it. The file is read
    // whole. A periodic dump of the parent's own worker may append to it, but
    // what was there before the forks must still be the beginning of the file,
    // whatever its size afterwards: a child that opened the file, with
    // truncation or not, rewrites at least the process info at its start.
    std::array<uint8_t, kParentProfileCapacity> profileBefore{};
    size_t profileBeforeLength = 0;
    if (options.parentProfile != nullptr)
    {
        profileBeforeLength = child_profiles::ReadWhole(options.parentProfile, profileBefore);
    }

    ForkChildFreesParentBlockCase(blocks);
    ForkExecCase(options);
    SpawnCase(childOpts);

    if (options.parentProfile != nullptr)
    {
        std::array<uint8_t, kParentProfileCapacity> profileAfter{};
        const size_t profileAfterLength = child_profiles::ReadWhole(options.parentProfile, profileAfter);
        const bool kept = profileAfterLength >= profileBeforeLength &&
                          std::memcmp(profileAfter.data(), profileBefore.data(), profileBeforeLength) == 0;
        ICHECK(kept,
               "the parent's profile was rewritten during the forks: its first bytes changed, or the file shrank");
    }

    AtforkHandlersCase();
    for (size_t i = 0; i < kExtraForks; i++)
    {
        AllocatingForkChildrenCase(i);
    }

    // The exec'd child and the shells have exited. Check their profile frames.
    if (childOutChecked)
    {
        const std::string_view execProgram =
            options.programName != nullptr ? child_profiles::BaseName(options.programName) : std::string_view{};
        CheckChildProfiles(childOut, execProgram);
    }

    // everything the parent still owns must be intact, then released
    // (blocks[0] went to the first fork's child and to the parent in case 1)
    itest::Blocks().CheckAll();
    for (size_t i = 1; i < kSetupBlocks; i++)
    {
        FreeTracked(blocks[i]);
    }
    ICHECK(itest::Blocks().Count() == 0, "the ledger is not empty at the end");

    StopIdleThreads(idle);
    return EXIT_SUCCESS;
}

} // namespace itest::workload
