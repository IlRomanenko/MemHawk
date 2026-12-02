#include "selfcheck.h"

#include "itest_support.h"

#include <sys/resource.h>
#include <sys/wait.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string_view>
#include <unistd.h>

namespace itest::workload
{
namespace
{

// The allocator entry points, read through volatile: the optimizer must not
// fold them. At -O3 -flto LLVM deletes a malloc/free pair it proves dead and
// drops a double free the same way; the controls must actually commit their
// mistakes at run time.
auto* volatile mallocFn = &malloc;
auto* volatile freeFn = &free;

// A deliberate control failure: the pattern control must print its FAIL line,
// otherwise the harness would be blind to a silently broken ledger.
void CheckPatternControl()
{
    uint8_t* p = static_cast<uint8_t*>(malloc(64)); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(p != nullptr, "malloc(64) returned nullptr");
    itest::Blocks().Track(p, 64);
    p[17] ^= 0xFF;
    itest::Blocks().Check(p);
}

// A positive control for MALLOC_PERTURB_: glibc fills every fresh allocation
// with perturb_byte ^ 0xff, here 0x5A. The block is larger than the tcache
// ever serves, so the fill cannot be skipped the way it is for a chunk handed
// back from there; the profiler writes its header in front of the user area
// and leaves the area itself alone. If this fails, the byte fill the other
// controls rely on is off.
void CheckPerturbControl()
{
    constexpr size_t kSize = 5000;
    constexpr uint8_t kFill = 0x5A; // 165 ^ 255
    auto* p = static_cast<uint8_t*>(mallocFn(kSize));
    ICHECK(p != nullptr, "malloc(5000) returned nullptr");
    // volatile reads: the bytes must really be looked at
    const auto* bytes = static_cast<const volatile uint8_t*>(p);
    for (size_t i = 0; i < kSize; i++)
    {
        if (bytes[i] != kFill)
        {
            itest::FailFormatted(__FILE__, __LINE__,
                                 "MALLOC_PERTURB_ did not fill a fresh block: byte %zu of %zu holds 0x%02x, "
                                 "expected 0x%02x",
                                 i, kSize, static_cast<unsigned>(bytes[i]), static_cast<unsigned>(kFill));
        }
    }
    freeFn(p);
}

// ---- the core dump limit of the harness

// The soft core dump limit of this process.
rlim_t SoftCoreLimit()
{
    return itest::ReadCoreLimit().rlim_cur;
}

// Init lowers the core dump limit unless ITEST_CORE_DUMPS is 1, and it leaves the hard limit
// alone. The first two checks look at what Init left; the second says nothing when the process
// started with a limit of 0 already, as after `ulimit -S -c 0`. The two settings are then tried
// from the hard limit, which is impossible only when the process started with a hard limit of 0,
// as after `ulimit -c 0`, which lowers both.
void CheckCoreDumpLimitControl()
{
    const rlimit limit = itest::ReadCoreLimit();
    ICHECK(limit.rlim_max == itest::g_coreLimitAtStart.rlim_max, "Init changed the hard core dump limit");
    ICHECK(limit.rlim_cur == 0, "Init did not lower the core dump limit");
    if (limit.rlim_max != 0)
    {
        rlimit raised = limit;
        raised.rlim_cur = limit.rlim_max;
        ICHECK(setrlimit(RLIMIT_CORE, &raised) == 0, "could not raise the core dump limit to the hard limit");
        ICHECK(setenv("ITEST_CORE_DUMPS", "1", 1) == 0, "could not set ITEST_CORE_DUMPS to 1");
        itest::ApplyCoreDumpPolicy(itest::ReadCoreLimit());
        ICHECK(SoftCoreLimit() == limit.rlim_max, "ITEST_CORE_DUMPS=1 must keep the core dump limit of the parent");
        ICHECK(setenv("ITEST_CORE_DUMPS", "0", 1) == 0, "could not set ITEST_CORE_DUMPS to 0");
        itest::ApplyCoreDumpPolicy(itest::ReadCoreLimit());
        ICHECK(SoftCoreLimit() == 0, "ITEST_CORE_DUMPS=0 must lower the core dump limit");
    }
    // the line the registration requires, first in the output: printed once every check has held
    std::fputs("selfcheck: core dump limit is 0\n", stderr);
    if (limit.rlim_max == 0)
    {
        std::fputs("selfcheck: the hard core dump limit was 0 from the start, nothing else can be checked\n", stderr);
    }
}

// Without the guard, the second free of the block must still be caught: the
// allocator's own free-time check aborts the process.
void DoubleFreeMistake()
{
    void* p = mallocFn(32);
    ICHECK(p != nullptr, "malloc(32) returned nullptr");
    freeFn(p);
    freeFn(p);
}

// ---- the judge of a mistake: a forked child commits it, the parent judges

// What the parent collects of the child's stderr: a fixed buffer, no heap.
constexpr size_t kChildStderrCapacity = 4096;
// The alarm the child arms first: a hang in it ends as a signal the parent
// reports, long before ctest's timeout.
constexpr unsigned int kChildAlarmSeconds = 10;
// The exit status of a child that could not redirect its stderr.
constexpr int kRedirectFailure = 3;

// True when needle occurs in text, byte for byte; a NUL byte is an ordinary byte.
// An empty needle occurs in any text, an empty one included.
bool Holds(std::string_view text, std::string_view needle)
{
    if (needle.size() > text.size())
    {
        return false;
    }
    for (size_t at = 0; at + needle.size() <= text.size(); at++)
    {
        if (text.substr(at, needle.size()) == needle)
        {
            return true;
        }
    }
    return false;
}

// Ends a failure line with "; its stderr: " and the first line the child
// wrote, or with a note that it wrote nothing.
void PrintChildStderrLine(std::string_view text)
{
    if (text.empty())
    {
        std::fputs("; its stderr: nothing\n", stderr);
        return;
    }
    const std::string_view firstLine = text.substr(0, std::min(text.find('\n'), text.size()));
    std::fprintf(stderr, "; its stderr: %.*s\n", static_cast<int>(firstLine.size()), firstLine.data());
}

// Reads the pipe to its end, or until the buffer is full: what the child wrote
// past the buffer is dropped, and the diagnostics judged here are one line.
// False when a read failed; length is what arrived all the same.
bool ReadToEnd(int fd, char* buffer, size_t& length)
{
    for (;;)
    {
        const ssize_t got = read(fd, buffer + length, kChildStderrCapacity - length);
        if (got == 0)
        {
            return true;
        }
        if (got < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return false;
        }
        length += static_cast<size_t>(got);
        if (length == kChildStderrCapacity)
        {
            return true;
        }
    }
}

// The child: its stderr becomes the pipe's write end, the alarm is armed, and
// then the mistake either ends it or it leaves normally, without a single
// atexit handler or static destructor of the parent's copy of the process.
[[noreturn]] void CommitMistake(int readEnd, int writeEnd, void (*mistake)())
{
    close(readEnd);
    if (dup2(writeEnd, STDERR_FILENO) == -1)
    {
        _exit(kRedirectFailure);
    }
    close(writeEnd);
    alarm(kChildAlarmSeconds);
    mistake();
    _exit(0);
}

} // namespace

int JudgeMistake(void (*mistake)(), int expectedSignal, std::string_view expectedDiagnostic, const char* marker)
{
    if (mistake == nullptr || marker == nullptr)
    {
        std::fputs("judge: JudgeMistake was given no mistake or no marker\n", stderr);
        return 1;
    }

    // the child must not inherit a half-filled stream: what the parent has
    // written is the parent's to flush
    std::fflush(stdout);
    std::fflush(stderr);

    int pipeEnds[2] = {-1, -1};
    // both ends close on exec: neither is meant to outlive this binary, and
    // the child's dup2 onto fd 2 gives the new descriptor no such flag
    if (pipe2(pipeEnds, O_CLOEXEC) != 0)
    {
        std::fprintf(stderr, "%s: pipe2 failed: errno %d\n", marker, errno);
        return 1;
    }

    const pid_t pid = fork();
    if (pid == 0)
    {
        CommitMistake(pipeEnds[0], pipeEnds[1], mistake);
    }
    if (pid == -1)
    {
        std::fprintf(stderr, "%s: fork failed: errno %d\n", marker, errno);
        close(pipeEnds[0]);
        close(pipeEnds[1]);
        return 1;
    }

    // the parent held the write end too: closed here, the pipe ends with the child
    close(pipeEnds[1]);

    int status = 0;
    pid_t waited = -1;
    for (;;)
    {
        waited = waitpid(pid, &status, 0);
        if (waited != -1)
        {
            break;
        }
        if (errno != EINTR)
        {
            break;
        }
    }
    if (waited == -1)
    {
        std::fprintf(stderr, "%s: waitpid failed: errno %d\n", marker, errno);
        close(pipeEnds[0]);
        return 1;
    }

    // the child is gone, so everything it wrote is in the pipe: read to the end
    char childStderr[kChildStderrCapacity];
    size_t length = 0;
    const bool readOk = ReadToEnd(pipeEnds[0], childStderr, length);
    close(pipeEnds[0]);
    if (!readOk)
    {
        std::fprintf(stderr, "%s: read of the child's stderr failed: errno %d\n", marker, errno);
        return 1;
    }
    // what the child wrote, as one view: the text searched and printed below
    const std::string_view childText(childStderr, length);

    if (WIFEXITED(status))
    {
        std::fprintf(stderr, "%s: the child exited with status %d; it was to die from signal %d", marker,
                     WEXITSTATUS(status), expectedSignal);
        PrintChildStderrLine(childText);
        return 1;
    }
    if (!WIFSIGNALED(status))
    {
        std::fprintf(stderr, "%s: the child neither exited nor died from a signal (wait status %d)\n", marker, status);
        return 1;
    }

    const int termSignal = WTERMSIG(status);
    if (termSignal != expectedSignal)
    {
        std::fprintf(stderr, "%s: the child died from signal %d, not from the expected %d", marker, termSignal,
                     expectedSignal);
        PrintChildStderrLine(childText);
        return 1;
    }
    if (!expectedDiagnostic.empty() && !Holds(childText, expectedDiagnostic))
    {
        std::fprintf(stderr, "%s: the child died from the expected signal %d, but its stderr does not hold \"%.*s\"",
                     marker, termSignal, static_cast<int>(expectedDiagnostic.size()), expectedDiagnostic.data());
        PrintChildStderrLine(childText);
        return 1;
    }
    std::fprintf(stderr, "%s: the child died from signal %d\n", marker, termSignal);
    return 0;
}

int RunSelfcheck(std::string_view caseName)
{
    if (caseName == "pattern")
    {
        CheckPatternControl();
        return 0;
    }
    if (caseName == "perturb")
    {
        CheckPerturbControl();
        return 0;
    }
    if (caseName == "core_limit")
    {
        CheckCoreDumpLimitControl();
        return 0;
    }
    if (caseName == "double_free")
    {
        return JudgeMistake(DoubleFreeMistake, SIGABRT, {}, "judge: double free");
    }

    std::fprintf(stderr, "unknown case: %.*s\n", static_cast<int>(caseName.size()), caseName.data());
    return 2;
}

} // namespace itest::workload
