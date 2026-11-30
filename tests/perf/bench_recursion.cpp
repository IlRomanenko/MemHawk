#include "common.h"

#include <span>

namespace
{
constexpr std::size_t kSize = 32;
constexpr unsigned kMaxDepth = 512;

[[gnu::noinline]] void recurse_alloc(std::span<void*> live)
{
    void* ptr = perf_test::allocate_at<0>(kSize);
    live.front() = ptr;
    if (live.size() > 1)
    {
        recurse_alloc(live.subspan(1));
    }
    perf_test::do_not_optimize(ptr);
}
} // namespace

int main()
{
    const char* provider = perf_test::verify_allocator();
    const auto threads = perf_test::workers();
    const auto iters = perf_test::iterations((1ULL << 17) * 64);
    const auto depth = perf_test::env_uint<std::size_t>("DEPTH", 64, kMaxDepth);
    perf_test::run_threads("recursion", provider, threads, iters, [=](uint32_t) {
        // recurse_alloc fills every slot in each batch before the frees.
        std::array<void*, kMaxDepth> live; // NOLINT(cppcoreguidelines-pro-type-member-init)
        // ITERS counts allocations, so a depth sweep keeps work constant.
        for (uint64_t done = 0; done < iters;)
        {
            const auto batch = std::span{live}.first(std::min<uint64_t>(depth, iters - done));
            recurse_alloc(batch);
            for (void* ptr : batch)
            {
                std::free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
            }
            done += batch.size();
        }
        return perf_test::Work{iters, iters, iters, iters * kSize};
    });
}
