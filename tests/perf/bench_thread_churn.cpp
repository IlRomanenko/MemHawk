#include "common.h"

int main()
{
    const char* provider = perf_test::verify_allocator();
    const auto rounds = perf_test::env_uint<uint64_t>("ROUNDS", 256, 1U << 20);
    const auto count = perf_test::env_uint<uint32_t>("THREADS_PER", 16, perf_test::kMaxThreads);
    const auto per_thread = perf_test::env_uint<uint64_t>("ALLOCS_PER", 1024, 1U << 20);
    constexpr std::size_t size = 64;
    std::vector<std::thread> workers;
    workers.reserve(count);
    const auto begun = perf_test::Clock::now();
    for (uint64_t round = 0; round < rounds; ++round)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            workers.emplace_back([=] {
                std::vector<void*> live;
                live.reserve(per_thread);
                for (uint64_t j = 0; j < per_thread; ++j)
                {
                    live.push_back(perf_test::allocate_at<0>(size));
                }
                for (void* ptr : live)
                {
                    std::free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
                }
            });
        }
        for (auto& worker : workers)
        {
            worker.join();
        }
        workers.clear();
    }
    const auto end = perf_test::Clock::now();
    const auto completed = rounds * count;
    const auto allocations = completed * per_thread;
    perf_test::emit("thread_churn", provider, count, rounds, {completed, allocations, allocations, allocations * size},
                    end - begun);
}
