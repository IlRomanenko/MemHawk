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
// Where the children's profiles go is the caller's decision, handed in
// through ForkCaseOptions: the children's full MEMHAWK_OPTS, whose
// logging.log_dir names a directory of their own; that directory; and the
// parent's own profile path. With no file name in the children's options the
// profiler writes memhawk_<program name>_<pid>_protobuf.binpb into that
// directory, which is why the test looks for the children's profiles by that
// suffix: none of them touches the parent's output file, whose size the parent
// stats across the forks and requires to never shrink. The test empties that
// directory first and checks, once every child is gone, that it holds at
// least three non-empty profiles: the exec'd child, and one shell process
// for each of system and popen. The _exit() children of the plain forks
// write nothing, by design. The neutral main passes no options, so none of
// this is checked there; the profiler-aware main passes all three.

#include "fork_cases.h"

#include "itest_support.h"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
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
    const pid_t waited = waitpid(pid, &status, 0);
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

// ---- the children's profiles: the files the normally exiting children
// ---- leave in ITEST_CHILD_OUT

constexpr char kProfileSuffix[] = "_protobuf.binpb";
constexpr size_t kPathCapacity = 4096;
// Three children of the workload exit normally and write a profile: the
// exec'd child, and one process for each of system() and popen(). Those two
// are given true, a shell builtin, so the shell runs it itself and exits
// (seen here with strace on bash: one execve of the shell and no further
// process). A shell that exec'd an external command in place would leave
// exactly one writer per spawn as well, so the bound does not depend on the
// shell. The profile file names are not pinned to a program name: they carry
// whatever shell system() uses here.
constexpr size_t kMinChildProfiles = 3;

void JoinPath(const char* dir, const char* name, char (&path)[kPathCapacity])
{
    const int len = std::snprintf(path, sizeof(path), "%s/%s", dir, name);
    const bool fits = len > 0 && static_cast<size_t>(len) < sizeof(path);
    ICHECK(fits, "the path of an entry of the children's profile directory did not fit");
}

// True when path lies inside dir. Trailing slashes of dir do not count.
bool PathIsInside(const char* dir, const char* path)
{
    size_t dirLen = std::strlen(dir);
    while (dirLen > 0 && dir[dirLen - 1] == '/')
    {
        dirLen--;
    }
    return std::strncmp(dir, path, dirLen) == 0 && path[dirLen] == '/';
}

// The profiler opens the profile file but does not create its directory: it
// is made here if a clean build removed it, and emptied, so a profile of an
// earlier run cannot pass for one of this run's.
void ClearChildProfileDir(const char* dir)
{
    if (mkdir(dir, 0755) != 0 && errno != EEXIST)
    {
        itest::FailFormatted(__FILE__, __LINE__, "mkdir of the children's profile directory failed: errno %d", errno);
    }
    DIR* const handle = opendir(dir);
    ICHECK(handle != nullptr, "opendir of the children's profile directory failed");
    for (;;)
    {
        errno = 0;
        const dirent* entry = readdir(handle);
        if (entry == nullptr)
        {
            break;
        }
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }
        char path[kPathCapacity];
        JoinPath(dir, entry->d_name, path);
        const int removed = std::remove(path);
        ICHECK(removed == 0, "an entry of the children's profile directory could not be removed");
    }
    ICHECK(errno == 0, "readdir of the children's profile directory failed");
    ICHECK(closedir(handle) == 0, "closedir of the children's profile directory failed");
}

// Counts the profiles in the children's directory and requires every one of
// them to hold data.
void CheckChildProfiles(const char* dir)
{
    DIR* const handle = opendir(dir);
    ICHECK(handle != nullptr, "opendir of the children's profile directory failed after the forks");
    size_t profiles = 0;
    for (;;)
    {
        errno = 0;
        const dirent* entry = readdir(handle);
        if (entry == nullptr)
        {
            break;
        }
        const size_t nameLen = std::strlen(entry->d_name);
        const size_t suffixLen = sizeof(kProfileSuffix) - 1;
        if (nameLen <= suffixLen || std::strcmp(entry->d_name + (nameLen - suffixLen), kProfileSuffix) != 0)
        {
            continue;
        }
        char path[kPathCapacity];
        JoinPath(dir, entry->d_name, path);
        struct stat status {};
        ICHECK(stat(path, &status) == 0, "stat of a child's profile failed");
        if (status.st_size == 0)
        {
            itest::FailFormatted(__FILE__, __LINE__, "the child profile %s is empty", entry->d_name);
        }
        profiles++;
    }
    ICHECK(errno == 0, "readdir of the children's profile directory failed");
    ICHECK(closedir(handle) == 0, "closedir of the children's profile directory failed");
    if (profiles < kMinChildProfiles)
    {
        itest::FailFormatted(__FILE__, __LINE__, "the children's profile directory holds %zu profiles, expected at least %zu",
                             profiles, kMinChildProfiles);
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
        static_cast<unsigned char*>(blocks[i])[0] = static_cast<unsigned char>(i);
    }
    for (size_t i = 0; i < kHandlerBlocks; i++)
    {
        ICHECK(static_cast<const unsigned char*>(blocks[i])[0] == static_cast<unsigned char>(i),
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
        // the children write into a directory of their own: the parent's profile
        // must lie outside it, or the two would be the same file
        if (options.parentProfile != nullptr)
        {
            ICHECK(!PathIsInside(childOut, options.parentProfile),
                   "the parent's profile lies inside the children's profile directory");
        }

        // before the first child runs: the directory exists and holds nothing
        ClearChildProfileDir(childOut);
    }

    std::array<std::thread, kIdleThreads> idle{};
    StartIdleThreads(idle);

    SetupBlocks blocks{};
    for (size_t i = 0; i < kSetupBlocks; i++)
    {
        blocks[i] = MallocTracked(32U + i * 8U);
    }
    ICHECK(itest::Blocks().Count() == kSetupBlocks, "the ledger does not hold every setup block");

    // the parent's profile file exists since the profiler's constructor; the
    // children of the next cases must never open it
    struct stat profileBefore {};
    if (options.parentProfile != nullptr)
    {
        ICHECK(stat(options.parentProfile, &profileBefore) == 0,
               "stat of the parent's profile file failed before the forks");
    }

    ForkChildFreesParentBlockCase(blocks);
    ForkExecCase(options);
    SpawnCase(childOpts);

    if (options.parentProfile != nullptr)
    {
        struct stat profileAfter {};
        ICHECK(stat(options.parentProfile, &profileAfter) == 0,
               "stat of the parent's profile file failed after the forks");
        ICHECK(profileAfter.st_size >= profileBefore.st_size, "the parent's profile file shrank during the forks");
    }

    AtforkHandlersCase();
    for (size_t i = 0; i < kExtraForks; i++)
    {
        AllocatingForkChildrenCase(i);
    }

    // every child is gone: each one that exited normally left a profile of
    // its own in the children's directory, with data in it
    if (childOutChecked)
    {
        CheckChildProfiles(childOut);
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
