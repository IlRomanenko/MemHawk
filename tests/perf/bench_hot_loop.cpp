#include "common.h"

int main()
{
    const char* provider = perf_test::verify_allocator();
    const auto threads = perf_test::workers();
    const auto iters = perf_test::iterations(1ULL << 22);
    const auto size = perf_test::env_uint<std::size_t>("ALLOC_SIZE", 64, perf_test::kMaxAllocationSize);
    perf_test::run_threads("hot_loop", provider, threads, iters, [=](uint32_t) {
        for (uint64_t i = 0; i < iters; ++i)
        {
            std::free(perf_test::allocate_at<0>(size)); // NOLINT(cppcoreguidelines-no-malloc)
        }
        return perf_test::Work{iters, iters, iters, iters * size};
    });
}
