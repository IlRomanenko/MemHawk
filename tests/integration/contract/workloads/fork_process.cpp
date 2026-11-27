#include "fork_process.h"

#include "itest_support.h"

#include "neighbours.h"

#include <sys/wait.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <list>
#include <unistd.h>

namespace itest::workload
{
namespace
{

void worker()
{
    constexpr const size_t Size = 1UL << 22;
    std::list<int> dq;
    for (size_t i = 0; i < Size; i++)
    {
        dq.emplace_back(i);
    }
    for (size_t i = 0; i < Size; i++)
    {
        dq.pop_front();
    }
}

} // namespace

int RunForkProcess()
{
    neighbours::Allocate();

    const auto begin = std::chrono::system_clock::now();

    auto pid = fork();
    if (pid == -1)
    {
        perror("Failed to fork");
        exit(-1);
    }

    if (pid == 0)
    {
        // child: a hanging child dies by SIGALRM instead of hanging the parent
        alarm(10);
        worker();
        return 0;
    }

    int status{};
    const auto res = waitpid(pid, &status, 0);
    if (res == -1)
    {
        perror("Failed to waitpid");
        exit(-1);
    }
    ICHECK(WIFEXITED(status), "the fork child did not exit normally");
    ICHECK(WEXITSTATUS(status) == 0, "the fork child exited with a non-zero status");

    const auto end = std::chrono::system_clock::now();

    std::cout << "Waited: " << std::chrono::duration_cast<std::chrono::milliseconds>(end - begin).count() << "ms"
              << std::endl;

    neighbours::CheckAllAndFree();

    return 0;
}

} // namespace itest::workload
