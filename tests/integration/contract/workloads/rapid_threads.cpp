#include "rapid_threads.h"

#include "itest_support.h"

#include "neighbours.h"

#include <list>
#include <thread>
#include <vector>

// Stress test for tracker ID recycling: rapidly creates and destroys many
// threads so that m_finishedTrackers pool sees high contention.

namespace itest::workload
{
namespace
{

void worker()
{
    std::list<int> data;
    for (int i = 0; i < 1000; ++i)
    {
        data.push_back(i);
    }
}

} // namespace

int RunRapidThreads()
{
    neighbours::Allocate();

    constexpr int Iterations = 250;
    constexpr int ThreadsPerIteration = 32;
    for (int it = 0; it < Iterations; ++it)
    {
        std::vector<std::thread> threads;
        threads.reserve(ThreadsPerIteration);
        for (int i = 0; i < ThreadsPerIteration; ++i)
        {
            threads.emplace_back(worker);
        }
        for (auto& t : threads)
        {
            t.join();
        }
    }

    neighbours::CheckAllAndFree();

    return 0;
}

} // namespace itest::workload
