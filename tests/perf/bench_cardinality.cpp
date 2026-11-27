/*
 * bench_cardinality — controlled number of unique allocation sites.
 *
 * What it measures: how memhawk degrades as the unique-trace working set
 * grows past the per-thread LRU capacity (default 256). Allocations are
 * routed through one of N distinct functions, each of which appears as
 * a different stack frame to the unwinder.
 *
 * Expected behavior:
 *   - N ≤ 256: hot working set fits in LRU. Overhead similar to bench_hot_loop.
 *   - N > 256: LRU thrashes, every allocation hits the global StacktraceTracker
 *     spinlock. Overhead should grow noticeably with N and with thread count.
 *
 * This is the benchmark to use to argue for or against sharding the global
 * tracker. If overhead doesn't grow with N, the lock isn't hot in practice.
 *
 * Tunables:
 *   THREADS     number of worker threads (default: hardware_concurrency)
 *   ITERS       allocations per thread   (default: 1 << 20)
 *   SITES       distinct call sites      (default: 1024)
 *   ALLOC_SIZE  bytes per allocation     (default: 64)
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

constexpr uint64_t MAX_SITES = 1024;

using FnPtr = void* (*)(std::size_t);

// Each `site<N>` is a distinct symbol → distinct return address → distinct
// stack frame to the unwinder. [[gnu::noinline]] prevents the compiler from
// folding instantiations together.
template <int N>
[[gnu::noinline]] void* site(std::size_t sz)
{
    auto* p = std::malloc(sz); // NOLINT(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
    perf_test::do_not_optimize(p);
    return p;
}

// Each `dispatch<N>` is a distinct symbol; combined with the chosen `site<M>`
// it gives 32 × 32 = 1024 distinct (caller, callee) pairs.
template <int N>
[[gnu::noinline]] void* dispatch(FnPtr fn, std::size_t sz)
{
    return fn(sz);
}

using DispatchFn = void* (*)(FnPtr, std::size_t);

template <std::size_t... Is>
constexpr auto make_site_array(std::index_sequence<Is...>)
{
    return std::array<FnPtr, sizeof...(Is)>{site<static_cast<int>(Is)>...};
}

template <std::size_t... Is>
constexpr auto make_dispatch_array(std::index_sequence<Is...>)
{
    return std::array<DispatchFn, sizeof...(Is)>{dispatch<static_cast<int>(Is)>...};
}

constexpr auto BASE_SITES = make_site_array(std::make_index_sequence<32>{});
constexpr auto DISPATCHES = make_dispatch_array(std::make_index_sequence<32>{});

} // namespace

int main()
{
    const uint32_t threads = static_cast<uint32_t>(
        perf_test::env_uint("THREADS", std::thread::hardware_concurrency()));
    const uint64_t iters = perf_test::env_uint("ITERS", 1ULL << 20);
    const uint64_t sites = std::min<uint64_t>(MAX_SITES, perf_test::env_uint("SITES", 1024));
    const std::size_t alloc_size = static_cast<std::size_t>(perf_test::env_uint("ALLOC_SIZE", 64));

    const auto worker = [iters, sites, alloc_size](uint32_t idx) -> uint64_t {
        perf_test::Rng rng(0xA11C0DE ^ (uint64_t(idx) << 32));
        std::vector<void*> live;
        live.reserve(1024);

        for (uint64_t i = 0; i < iters; ++i)
        {
            const auto pick = rng.next_in(sites);
            const auto outer_idx = pick & 31;
            const auto inner_idx = (pick >> 5) & 31;
            void* p = DISPATCHES[outer_idx](BASE_SITES[inner_idx], alloc_size);
            live.push_back(p);
            if (live.size() >= 64)
            {
                std::free(live.back()); // NOLINT(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
                live.pop_back();
            }
        }
        for (void* p : live)
        {
            std::free(p); // NOLINT(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
        }
        return iters + live.size();
    };

    auto r = perf_test::run_threads("cardinality", threads, iters, worker);
    perf_test::emit(r);
    return 0;
}
