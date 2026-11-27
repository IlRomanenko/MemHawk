/*
 * bench_hot_loop — single-site allocation in a tight loop.
 *
 * What it measures: best-case overhead. One call site means 100% LRU hit
 * rate after the first allocation; per-allocation work is dominated by:
 *   - the actual malloc/free pair
 *   - the unwinder (libunwind / frame-pointer)
 *   - the tracker bookkeeping under the per-thread spinlock
 *
 * What it does NOT measure: anything realistic. Use it as the lower bound
 * on memhawk's overhead. Real workloads will be slower.
 *
 * Tunables (environment variables):
 *   THREADS  number of worker threads (default: hardware_concurrency)
 *   ITERS    allocations per thread   (default: 1 << 22)
 */

#include "common.h"

#include <cstdint>
#include <list>
#include <thread>

int main()
{
    const uint32_t threads = static_cast<uint32_t>(
        perf_test::env_uint("THREADS", std::thread::hardware_concurrency()));
    const uint64_t iters = perf_test::env_uint("ITERS", 1ULL << 22);

    const auto worker = [iters](uint32_t /*idx*/) -> uint64_t {
        std::list<int> dq;
        for (uint64_t i = 0; i < iters; ++i)
        {
            dq.emplace_back(static_cast<int>(i));
        }
        for (uint64_t i = 0; i < iters; ++i)
        {
            dq.pop_front();
        }
        return iters * 2; // allocs + deallocs
    };

    auto r = perf_test::run_threads("hot_loop", threads, iters, worker);
    perf_test::emit(r);
    return 0;
}
