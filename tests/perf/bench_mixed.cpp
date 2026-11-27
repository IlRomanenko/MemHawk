/*
 * bench_mixed — realistic mix of sizes and call sites, balanced alloc/free.
 *
 * What it measures: steady-state overhead under conditions resembling a
 * typical server workload. 16 distinct call sites (fits comfortably in
 * the LRU), log-uniform allocation sizes from 8B to 64KB, and a
 * live-set bounded at LIVE_CAP so allocations and frees are balanced.
 *
 * This is the benchmark I'd use to publish a "representative" overhead
 * number — more honest than bench_hot_loop, less adversarial than
 * bench_cardinality.
 *
 * Tunables:
 *   THREADS    workers (default: hardware_concurrency)
 *   ITERS      iterations per worker  (default: 1 << 19)
 *   LIVE_CAP   live working set size  (default: 4096)
 *   MIN_SIZE   smallest alloc bytes   (default: 8)
 *   MAX_SIZE   largest alloc bytes    (default: 65536)
 */

#include "common.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace
{

[[gnu::noinline]] void* alloc_small_string(std::size_t sz)  { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_small_struct(std::size_t sz)  { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_small_node(std::size_t sz)    { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_small_buffer(std::size_t sz)  { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_medium_struct(std::size_t sz) { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_medium_array(std::size_t sz)  { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_medium_object(std::size_t sz) { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_medium_string(std::size_t sz) { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_buffer_4k(std::size_t sz)     { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_buffer_8k(std::size_t sz)     { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_buffer_16k(std::size_t sz)    { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_buffer_32k(std::size_t sz)    { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_large_buf(std::size_t sz)     { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_large_arr(std::size_t sz)     { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_large_obj(std::size_t sz)     { return std::malloc(sz); }
[[gnu::noinline]] void* alloc_misc(std::size_t sz)          { return std::malloc(sz); }

using FnPtr = void* (*)(std::size_t);
constexpr FnPtr SITES[16] = {
    alloc_small_string,  alloc_small_struct,  alloc_small_node,    alloc_small_buffer,
    alloc_medium_struct, alloc_medium_array,  alloc_medium_object, alloc_medium_string,
    alloc_buffer_4k,     alloc_buffer_8k,     alloc_buffer_16k,    alloc_buffer_32k,
    alloc_large_buf,     alloc_large_arr,     alloc_large_obj,     alloc_misc,
};

// Log-uniform random size in [min, max]: pick a random bit-width.
inline std::size_t pick_size(perf_test::Rng& rng, std::size_t min, std::size_t max)
{
    const auto lo_bits = 64 - __builtin_clzll(min ? min : 1);
    const auto hi_bits = 64 - __builtin_clzll(max);
    const auto bits = lo_bits + static_cast<int>(rng.next_in(static_cast<uint64_t>(hi_bits - lo_bits + 1)));
    auto v = (1ULL << (bits - 1)) + rng.next_in(1ULL << (bits - 1));
    if (v < min) v = min;
    if (v > max) v = max;
    return static_cast<std::size_t>(v);
}

struct Entry { void* p; };

} // namespace

int main()
{
    const uint32_t threads = static_cast<uint32_t>(
        perf_test::env_uint("THREADS", std::thread::hardware_concurrency()));
    const uint64_t iters = perf_test::env_uint("ITERS", 1ULL << 19);
    const uint32_t live_cap = static_cast<uint32_t>(perf_test::env_uint("LIVE_CAP", 4096));
    const std::size_t min_sz = static_cast<std::size_t>(perf_test::env_uint("MIN_SIZE", 8));
    const std::size_t max_sz = static_cast<std::size_t>(perf_test::env_uint("MAX_SIZE", 65536));

    const auto worker = [&](uint32_t idx) -> uint64_t {
        perf_test::Rng rng(0xCAFEBABEULL ^ (uint64_t(idx) << 32));
        std::vector<Entry> live;
        live.reserve(live_cap);
        uint64_t allocs = 0;

        for (uint64_t i = 0; i < iters; ++i)
        {
            const auto site = rng.next_in(16);
            const auto sz = pick_size(rng, min_sz, max_sz);
            void* p = SITES[site](sz);
            std::memset(p, 0, std::min<std::size_t>(sz, 64)); // touch a cache line
            ++allocs;

            if (live.size() >= live_cap)
            {
                const auto victim = rng.next_in(live.size());
                std::free(live[victim].p);
                live[victim].p = p;
                ++allocs; // count the free as an "alloc" event for throughput
            }
            else
            {
                live.push_back({p});
            }
        }
        for (auto& e : live)
        {
            std::free(e.p);
            ++allocs;
        }
        return allocs;
    };

    auto r = perf_test::run_threads("mixed", threads, iters, worker);
    perf_test::emit(r);
    return 0;
}
