#include "common.h"

#include <array>
#include <utility>

namespace
{
constexpr std::size_t kMaxSites = 1024;

constexpr auto sites = perf_test::allocation_sites(std::make_index_sequence<kMaxSites>{});
} // namespace

int main()
{
    const char* provider = perf_test::verify_allocator();
    const auto threads = perf_test::workers();
    const auto iters = perf_test::iterations(1ULL << 20);
    const auto count = perf_test::env_uint<std::size_t>("SITES", kMaxSites, kMaxSites);
    const auto size = perf_test::env_uint<std::size_t>("ALLOC_SIZE", 64, perf_test::kMaxAllocationSize);
    perf_test::run_threads("cardinality", provider, threads, iters, [=](uint32_t) {
        // Cycling makes the working set and its reuse distance reproducible.
        std::size_t site = 0;
        for (uint64_t i = 0; i < iters; ++i)
        {
            std::free(sites[site](size)); // NOLINT(cppcoreguidelines-no-malloc)
            site = (site + 1) % count;
        }
        return perf_test::Work{iters, iters, iters, iters * size};
    });
}
