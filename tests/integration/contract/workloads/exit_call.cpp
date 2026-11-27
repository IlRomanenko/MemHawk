#include "exit_call.h"

#include "itest_support.h"

#include "neighbours.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <list>
#include <thread>

// Calls exit() directly instead of returning from main: function-scope
// destructors do not run, so whatever a library has to finalize it must do
// from its own destructor, and the blocks of threads that finished, as well
// as of those still alive, must come through it intact. What the profiler
// does on that path is the profiler suite's business
// (memhawk/itest_exit_call.cpp).

namespace itest::workload
{
namespace
{

constexpr int ThreadCount = 8;
std::atomic<int> g_done{0};

void worker()
{
    std::list<int> data;
    for (int i = 0; i < 20000; ++i)
    {
        data.push_back(i);
    }
    data.clear();
    g_done.fetch_add(1, std::memory_order_release);
}

} // namespace

int RunExitCall()
{
    neighbours::Allocate();

    for (int i = 0; i < ThreadCount; ++i)
    {
        std::thread t(worker);
        t.detach();
    }
    while (g_done.load(std::memory_order_acquire) < ThreadCount)
    {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    neighbours::CheckAllAndFree();
    exit(0);
}

} // namespace itest::workload
