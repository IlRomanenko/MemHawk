#pragma once

/*
 * Shared utilities for memhawk performance benchmarks.
 *
 * Design goals:
 *   - No external deps beyond the C++ standard library.
 *   - Runnable with and without LD_PRELOAD=libmemhawk.so for direct ratio.
 *   - CSV-style output so the driver script can aggregate.
 *   - Reproducible: every bench seeds RNG with a fixed constant.
 *
 * Output format (one line per run, written to stdout):
 *   bench=<name>,threads=<N>,iters=<M>,allocs=<count>,time_ms=<ms>,allocs_per_sec=<rate>
 *
 * Anything else goes to stderr.
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace perf_test
{

inline uint64_t parse_uint(const char* s, uint64_t fallback)
{
    if (!s || !*s)
    {
        return fallback;
    }
    char* end = nullptr;
    const auto v = std::strtoull(s, &end, 10);
    if (end == s)
    {
        return fallback;
    }
    return v;
}

inline uint64_t env_uint(const char* name, uint64_t fallback)
{
    return parse_uint(std::getenv(name), fallback);
}

// Simple xorshift64 — deterministic, fast, no allocations.
struct Rng
{
    uint64_t state;
    explicit Rng(uint64_t seed) : state{seed ? seed : 0x9E3779B97F4A7C15ULL} {}
    uint64_t next()
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }
    uint64_t next_in(uint64_t bound) { return next() % bound; }
};

// Barrier so all worker threads start measurement at the same time.
class Barrier
{
public:
    explicit Barrier(uint32_t count) : m_remaining(count), m_total(count) {}

    void wait()
    {
        std::unique_lock lock(m_mt);
        const auto generation = m_generation;
        if (--m_remaining == 0)
        {
            m_remaining = m_total;
            ++m_generation;
            m_cv.notify_all();
            return;
        }
        m_cv.wait(lock, [&] { return generation != m_generation; });
    }

private:
    std::mutex m_mt;
    std::condition_variable m_cv;
    uint32_t m_remaining;
    uint32_t m_total;
    uint64_t m_generation{0};
};

struct Result
{
    std::string name;
    uint32_t threads{1};
    uint64_t iters{0};
    uint64_t allocs{0};
    uint64_t time_ms{0};
};

inline void emit(const Result& r)
{
    const auto rate = r.time_ms > 0
        ? static_cast<uint64_t>(static_cast<double>(r.allocs) * 1000.0 / static_cast<double>(r.time_ms))
        : 0ULL;
    std::printf("bench=%s,threads=%u,iters=%llu,allocs=%llu,time_ms=%llu,allocs_per_sec=%llu\n",
                r.name.c_str(), r.threads,
                static_cast<unsigned long long>(r.iters),
                static_cast<unsigned long long>(r.allocs),
                static_cast<unsigned long long>(r.time_ms),
                static_cast<unsigned long long>(rate));
    std::fflush(stdout);
}

// Drives a multi-threaded benchmark. `worker(thread_idx)` should perform the
// timed work and return the number of allocations it issued.
template <typename WorkerFn>
inline Result run_threads(std::string name, uint32_t thread_count, uint64_t iters, WorkerFn worker)
{
    std::vector<std::thread> threads;
    threads.reserve(thread_count);
    std::vector<uint64_t> allocs_per_thread(thread_count, 0);

    Barrier start(thread_count + 1);
    std::atomic<uint64_t> finished{0};
    std::mutex done_mt;
    std::condition_variable done_cv;

    for (uint32_t i = 0; i < thread_count; ++i)
    {
        threads.emplace_back([&, i] {
            start.wait();
            allocs_per_thread[i] = worker(i);
            if (++finished == thread_count)
            {
                const std::lock_guard lock(done_mt);
                done_cv.notify_all();
            }
        });
    }

    start.wait();
    const auto t0 = std::chrono::steady_clock::now();

    {
        std::unique_lock lock(done_mt);
        done_cv.wait(lock, [&] { return finished == thread_count; });
    }
    const auto t1 = std::chrono::steady_clock::now();

    for (auto& t : threads)
    {
        if (t.joinable())
        {
            t.join();
        }
    }

    Result r;
    r.name = std::move(name);
    r.threads = thread_count;
    r.iters = iters;
    r.allocs = 0;
    for (auto a : allocs_per_thread)
    {
        r.allocs += a;
    }
    r.time_ms = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
    return r;
}

// Stops the optimizer from eliding the result of a computation.
template <typename T>
inline void do_not_optimize(T const& value)
{
    asm volatile("" : : "r,m"(value) : "memory");
}

} // namespace perf_test
