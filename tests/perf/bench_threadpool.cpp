/*
 * bench_threadpool — many threads, each from a disjoint set of call sites.
 *
 * What it measures: multi-thread scaling. Each worker thread allocates from
 * a small set of sites distinct to that worker, so per-thread LRUs stay hot
 * but distinct trackers accumulate independently. This exercises:
 *   - per-thread tracker contention (none expected — each thread has its own)
 *   - the worker thread's WorkerUpdateData sweep across many m_thTrackers
 *   - lock contention on m_thTrackersMt between worker and host threads
 *
 * If memhawk overhead grows non-linearly with thread count here, the
 * culprit is the worker iteration holding m_thTrackersMt during the sweep.
 *
 * Tunables:
 *   THREADS  number of worker threads (default: hardware_concurrency * 2)
 *   ITERS    allocs per worker        (default: 1 << 19)
 */

#include "common.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using FnPtr = void* (*)(std::size_t);

template <int N>
[[gnu::noinline]] void* worker_site(std::size_t sz)
{
    return std::malloc(sz); // NOLINT(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
}

template <std::size_t... Is>
constexpr auto make_worker_sites(std::index_sequence<Is...>)
{
    return std::array<FnPtr, sizeof...(Is)>{worker_site<static_cast<int>(Is)>...};
}

constexpr auto WORKER_SITES = make_worker_sites(std::make_index_sequence<64>{});

} // namespace

int main()
{
    const uint32_t threads = static_cast<uint32_t>(
        perf_test::env_uint("THREADS", static_cast<uint64_t>(std::thread::hardware_concurrency()) * 2));
    const uint64_t iters = perf_test::env_uint("ITERS", 1ULL << 19);

    const auto worker = [iters](uint32_t idx) -> uint64_t {
        const auto site = WORKER_SITES[idx % 64];
        std::vector<void*> live;
        live.reserve(256);
        uint64_t ops = 0;

        for (uint64_t i = 0; i < iters; ++i)
        {
            live.push_back(site(64));
            ++ops;
            if (live.size() >= 128)
            {
                std::free(live.front()); // NOLINT(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
                live.erase(live.begin());
                ++ops;
            }
        }
        for (void* p : live)
        {
            std::free(p); // NOLINT(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
            ++ops;
        }
        return ops;
    };

    auto r = perf_test::run_threads("threadpool", threads, iters, worker);
    perf_test::emit(r);
    return 0;
}
