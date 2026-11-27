#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "itest_support.h"

#include "selfcheck.h"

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
    unsigned char* p = static_cast<unsigned char*>(malloc(64)); // NOLINT(cppcoreguidelines-no-malloc)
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
    constexpr unsigned char kFill = 0x5A; // 165 ^ 255
    auto* p = static_cast<unsigned char*>(mallocFn(kSize));
    ICHECK(p != nullptr, "malloc(5000) returned nullptr");
    // volatile reads: the bytes must really be looked at
    const auto* bytes = static_cast<const volatile unsigned char*>(p);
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

// True when needle occurs in the first length bytes of text.
bool Holds(const char* text, size_t length, const char* needle)
{
    const size_t needleLength = std::strlen(needle);
    if (needleLength > length)
    {
        return false;
    }
    for (size_t i = 0; i + needleLength <= length; i++)
    {
        if (std::memcmp(text + i, needle, needleLength) == 0)
        {
            return true;
        }
    }
    return false;
}

// Ends a failure line with "; its stderr: " and the first line the child
// wrote, or with a note that it wrote nothing.
void PrintChildStderrLine(const char* text, size_t length)
{
    if (length == 0)
    {
        std::fputs("; its stderr: nothing\n", stderr);
        return;
    }
    size_t line = 0;
    while (line < length && text[line] != '\n')
    {
        line++;
    }
    std::fprintf(stderr, "; its stderr: %.*s\n", static_cast<int>(line), text);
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

int JudgeMistake(void (*mistake)(), int expectedSignal, const char* expectedDiagnostic, const char* marker)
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

    if (WIFEXITED(status))
    {
        std::fprintf(stderr, "%s: the child exited with status %d; it was to die from signal %d", marker,
                     WEXITSTATUS(status), expectedSignal);
        PrintChildStderrLine(childStderr, length);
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
        PrintChildStderrLine(childStderr, length);
        return 1;
    }
    if (expectedDiagnostic != nullptr && !Holds(childStderr, length, expectedDiagnostic))
    {
        std::fprintf(stderr, "%s: the child died from the expected signal %d, but its stderr does not hold \"%s\"",
                     marker, termSignal, expectedDiagnostic);
        PrintChildStderrLine(childStderr, length);
        return 1;
    }
    std::fprintf(stderr, "%s: the child died from signal %d\n", marker, termSignal);
    return 0;
}

int RunSelfcheck(const char* caseName)
{
    if (std::strcmp(caseName, "pattern") == 0)
    {
        CheckPatternControl();
        return 0;
    }
    if (std::strcmp(caseName, "perturb") == 0)
    {
        CheckPerturbControl();
        return 0;
    }
    if (std::strcmp(caseName, "double_free") == 0)
    {
        return JudgeMistake(DoubleFreeMistake, SIGABRT, nullptr, "judge: double free");
    }

    std::fprintf(stderr, "unknown case: %s\n", caseName);
    return 2;
}

} // namespace itest::workload
