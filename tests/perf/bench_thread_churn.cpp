/*
 * bench_thread_churn — create/destroy threads rapidly.
 *
 * What it measures: the thread-registration / -finalization machinery.
 * Each thread:
 *   - is registered on first allocation (RegisterThread, m_thTrackersMt)
 *   - allocates a small workload
 *   - exits, running ~ThreadTrackerFinalizer (recycles tracker into m_finishedTrackers)
 *
 * This exercises the load-bearing tracker-recycling path. If creating
 * threads is much slower under memhawk than baseline, the cost is in
 * RegisterThread + tracker construction, not in the allocations themselves.
 *
 * Tunables:
 *   ROUNDS         number of churn rounds            (default: 256)
 *   THREADS_PER    threads created per round         (default: 16)
 *   ALLOCS_PER     allocs per spawned thread         (default: 1024)
 */

#include "common.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <vector>

namespace
{

[[gnu::noinline]] void* short_lived_alloc(std::size_t sz) { return std::malloc(sz); }

} // namespace

int main()
{
    const uint64_t rounds = perf_test::env_uint("ROUNDS", 256);
    const uint64_t threads_per = perf_test::env_uint("THREADS_PER", 16);
    const uint64_t allocs_per = perf_test::env_uint("ALLOCS_PER", 1024);

    const auto t0 = std::chrono::steady_clock::now();
    uint64_t total_allocs = 0;
    uint64_t total_threads = 0;

    for (uint64_t r = 0; r < rounds; ++r)
    {
        std::vector<std::thread> ts;
        ts.reserve(threads_per);
        for (uint64_t i = 0; i < threads_per; ++i)
        {
            ts.emplace_back([allocs_per]() {
                std::vector<void*> live;
                live.reserve(allocs_per);
                for (uint64_t k = 0; k < allocs_per; ++k)
                {
                    live.push_back(short_lived_alloc(64));
                }
                for (void* p : live)
                {
                    std::free(p);
                }
            });
            ++total_threads;
        }
        for (auto& t : ts)
        {
            t.join();
        }
        total_allocs += threads_per * allocs_per * 2;
    }
    const auto t1 = std::chrono::steady_clock::now();

    perf_test::Result rr;
    rr.name = "thread_churn";
    rr.threads = static_cast<uint32_t>(threads_per);
    rr.iters = rounds;
    rr.allocs = total_allocs;
    rr.time_ms = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
    perf_test::emit(rr);

    std::fprintf(stderr, "thread_churn: total_threads_created=%lu\n", total_threads);
    return 0;
}
