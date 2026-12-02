#include "not_joined_threads.h"

#include "itest_support.h"
#include "neighbours.h"

#include <cstddef>
#include <cstdio>
#include <list>
#include <thread>
#include <vector>

namespace itest::workload
{
namespace
{

void worker()
{
    std::list<size_t> data;
    for (size_t i = 0; i < 100'000; i++)
    {
        data.push_back(i);
    }
    data.clear();
}

} // namespace

int RunNotJoinedThreads()
{
    neighbours::Allocate();

    constexpr const auto ThreadsCount = 8;
    printf("before threads creation\n");
    std::vector<std::thread> threads;
    threads.reserve(ThreadsCount);
    for (size_t i = 0; i < ThreadsCount; i++)
    {
        threads.emplace_back(worker);
        threads.back().detach();
    }
    printf("main finishes\n");

    // The neighbours are checked here, before main returns with the threads
    // still allocating: the check covers the start of the run, and the exit
    // status is what judges the shutdown.
    neighbours::CheckAllAndFree();

    return 0;
}

} // namespace itest::workload
