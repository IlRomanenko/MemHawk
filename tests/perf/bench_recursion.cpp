/*
 * bench_recursion — deep recursive function allocating at each frame.
 *
 * What it measures: the recursion-collapse fast path. A recursive function
 * that allocates at every frame produces stack traces with N repeats of the
 * same frame. With collapse, the trace gets reduced to one frame; without it,
 * each depth becomes a unique trace and the LRU thrashes.
 *
 * If memhawk overhead is roughly flat across DEPTH values, the collapse is
 * working as intended. If overhead grows linearly with DEPTH, the collapse
 * isn't being applied (or the AVX path isn't taken).
 *
 * Tunables:
 *   THREADS  workers                          (default: hardware_concurrency)
 *   ITERS    full recursion calls per worker  (default: 1 << 17)
 *   DEPTH    recursion depth                  (default: 64)
 */

#include "common.h"

#include <cstdint>
#include <cstdlib>
#include <thread>
#include <vector>

namespace
{

[[gnu::noinline]] void recurse_alloc(int depth, std::vector<void*>& live)
{
    if (depth == 0)
    {
        return;
    }
    void* p = std::malloc(32);
    perf_test::do_not_optimize(p);
    live.push_back(p);
    recurse_alloc(depth - 1, live);
}

} // namespace

int main()
{
    const uint32_t threads = static_cast<uint32_t>(
        perf_test::env_uint("THREADS", std::thread::hardware_concurrency()));
    const uint64_t iters = perf_test::env_uint("ITERS", 1ULL << 17);
    const int depth = static_cast<int>(perf_test::env_uint("DEPTH", 64));

    const auto worker = [iters, depth](uint32_t /*idx*/) -> uint64_t {
        std::vector<void*> live;
        live.reserve(static_cast<std::size_t>(depth));
        uint64_t total = 0;

        for (uint64_t i = 0; i < iters; ++i)
        {
            live.clear();
            recurse_alloc(depth, live);
            total += live.size();
            for (void* p : live)
            {
                std::free(p);
            }
            total += live.size();
        }
        return total;
    };

    auto r = perf_test::run_threads("recursion", threads, iters, worker);
    perf_test::emit(r);
    std::fprintf(stderr, "recursion: depth=%d\n", depth);
    return 0;
}
