#pragma once

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <charconv>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace perf_test
{

using Clock = std::chrono::steady_clock;
constexpr uint32_t kMaxThreads = 256;
constexpr uint64_t kMaxIterations = 1ULL << 30;
constexpr std::size_t kMaxAllocationSize = 1U << 24;

[[noreturn]] inline void fail(const char* message)
{
    std::fprintf(stderr, "benchmark: %s\n", message);
    std::exit(EXIT_FAILURE);
}

template <std::unsigned_integral T>
    requires(!std::same_as<T, bool>)
T env_uint(const char* name, T fallback, T maximum = std::numeric_limits<T>::max(), T minimum = 1)
{
    const char* value = std::getenv(name);
    if (value == nullptr)
    {
        return fallback;
    }
    T result{};
    const auto* end = value + std::strlen(value);
    const auto parsed = std::from_chars(value, end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || result < minimum || result > maximum)
    {
        std::fprintf(stderr, "benchmark: %s must be an integer in [%llu, %llu], got '%s'\n", name,
                     static_cast<unsigned long long>(minimum), static_cast<unsigned long long>(maximum), value);
        std::exit(EXIT_FAILURE);
    }
    return result;
}

inline uint32_t workers()
{
    return env_uint<uint32_t>("THREADS", std::clamp(std::thread::hardware_concurrency(), 1U, 8U), kMaxThreads);
}

inline uint64_t iterations(uint64_t fallback)
{
    return env_uint("ITERS", fallback, kMaxIterations);
}

inline uint64_t seed()
{
    return env_uint<uint64_t>("BENCH_SEED", 1, std::numeric_limits<uint64_t>::max(), 0);
}

template <typename T>
inline void do_not_optimize(const T& value)
{
    // Keep the benchmark operation observable in optimized builds.
    asm volatile("" : : "r,m"(value) : "memory"); // NOLINT(portability-no-assembler)
}

// Emit a distinct immediate per specialization and retain work after malloc,
// so identical-code folding and tail calls cannot erase these stack frames.
// The workloads call malloc and free directly to exercise the selected allocator.
template <std::size_t Site>
[[gnu::noinline]] void* allocate_at(std::size_t size)
{
    void* ptr = std::malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
    if (ptr == nullptr)
    {
        std::fprintf(stderr, "benchmark: malloc(%zu) failed\n", size);
        std::exit(EXIT_FAILURE);
    }
    volatile std::size_t site_id = Site;
    (void)site_id;
    do_not_optimize(ptr);
    return ptr;
}

template <std::size_t... Sites>
consteval auto allocation_sites(std::index_sequence<Sites...>)
{
    using Allocate = void* (*)(std::size_t);
    return std::array<Allocate, sizeof...(Sites)>{&allocate_at<Sites>...};
}

inline const char* verify_allocator()
{
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&std::malloc), &info) == 0 || info.dli_fname == nullptr)
    {
        fail("could not identify the malloc provider");
    }
    const char* slash = std::strrchr(info.dli_fname, '/');
    const char* base = slash == nullptr ? info.dli_fname : slash + 1;
    const char* expected = std::getenv("BENCH_EXPECT_ALLOCATOR");
    if (expected != nullptr)
    {
        struct stat want{};
        struct stat actual{};
        const bool matches = std::string_view(expected) == "libc"
                                 ? std::string_view(base) == "libc.so.6"
                                 : stat(expected, &want) == 0 && stat(info.dli_fname, &actual) == 0 &&
                                       want.st_dev == actual.st_dev && want.st_ino == actual.st_ino;
        if (!matches)
        {
            std::fprintf(stderr, "benchmark: malloc provider mismatch: expected %s, got %s\n", expected,
                         info.dli_fname);
            std::exit(EXIT_FAILURE);
        }
    }
    // The canonical path isn't needed in the result. The runner records the
    // configured binary/library path and checks the provider by inode above.
    return base;
}

struct Work
{
    uint64_t completed = 0;
    uint64_t allocations = 0;
    uint64_t frees = 0;
    uint64_t requested_bytes = 0;
};

inline void emit(const char* name, const char* provider, uint32_t threads, uint64_t iterations_per_worker,
                 const Work& work, Clock::duration elapsed)
{
    // VmHWM belongs to the workload's address space. ru_maxrss can include
    // the high-water mark inherited from the launcher before exec.
    char status[4096]{};
    const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        fail("could not open /proc/self/status");
    }
    const auto bytes = read(fd, status, sizeof(status) - 1);
    close(fd);
    if (bytes <= 0)
    {
        fail("could not read workload peak RSS");
    }
    const std::string_view fields(status, static_cast<std::size_t>(bytes));
    constexpr std::string_view rss_field = "\nVmHWM:";
    const auto peak = fields.find(rss_field);
    if (peak == std::string_view::npos)
    {
        fail("could not read workload peak RSS");
    }
    const auto value = fields.find_first_not_of(" \t", peak + rss_field.size());
    if (value == std::string_view::npos)
    {
        fail("could not read workload peak RSS");
    }
    uint64_t rss = 0;
    const auto* fields_end = fields.data() + fields.size();
    const auto parsed = std::from_chars(fields.data() + value, fields_end, rss);
    if (parsed.ec != std::errc{} || !std::string_view(parsed.ptr, fields_end).starts_with(" kB\n"))
    {
        fail("could not read workload peak RSS");
    }
    const auto elapsed_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
    std::printf("PERF_RESULT bench=%s,provider=%s,threads=%u,iterations_per_worker=%llu,completed_iterations=%llu,"
                "allocations=%llu,frees=%llu,requested_bytes=%llu,workload_ns=%lld,peak_rss_kib=%llu\n",
                name, provider, threads, static_cast<unsigned long long>(iterations_per_worker),
                static_cast<unsigned long long>(work.completed), static_cast<unsigned long long>(work.allocations),
                static_cast<unsigned long long>(work.frees), static_cast<unsigned long long>(work.requested_bytes),
                static_cast<long long>(elapsed_ns), static_cast<unsigned long long>(rss));
}

// Each worker records its own end before returning. Joining then makes all
// timestamps and totals visible without adding join latency to workload time.
template <typename Worker>
void run_threads(const char* name, const char* provider, uint32_t count, uint64_t iters, Worker worker)
{
    struct Result
    {
        Work work;
        Clock::time_point end;
    };

    std::vector<Result> results(count);
    std::vector<std::thread> threads;
    threads.reserve(count);
    Clock::time_point begun;
    std::barrier start(static_cast<std::ptrdiff_t>(count) + 1, [&]() noexcept { begun = Clock::now(); });
    for (uint32_t index = 0; index < count; ++index)
    {
        threads.emplace_back([&, index] {
            start.arrive_and_wait();
            const Work work = worker(index);
            const auto end = Clock::now();
            results[index] = {work, end};
        });
    }
    start.arrive_and_wait();
    for (auto& thread : threads)
    {
        thread.join();
    }

    Work total;
    auto end = begun;
    for (const auto& result : results)
    {
        total.completed += result.work.completed;
        total.allocations += result.work.allocations;
        total.frees += result.work.frees;
        total.requested_bytes += result.work.requested_bytes;
        end = std::max(end, result.end);
    }
    emit(name, provider, count, iters, total, end - begun);
}

} // namespace perf_test
