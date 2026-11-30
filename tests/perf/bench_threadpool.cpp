#include "common.h"

#include <array>
#include <utility>

namespace
{
constexpr auto sites = perf_test::allocation_sites(std::make_index_sequence<perf_test::kMaxThreads>{});
} // namespace

int main()
{
    const char* provider = perf_test::verify_allocator();
    const auto threads = perf_test::workers();
    const auto iters = perf_test::iterations(1ULL << 19);
    constexpr std::size_t size = 64;
    perf_test::run_threads("threadpool", provider, threads, iters, [=](uint32_t index) {
        std::array<void*, 128> live{};
        for (uint64_t i = 0; i < iters; ++i)
        {
            auto& slot = live[i % live.size()];
            if (slot != nullptr)
            {
                std::free(slot); // NOLINT(cppcoreguidelines-no-malloc)
            }
            slot = sites[index](size);
        }
        for (void* ptr : live)
        {
            if (ptr != nullptr)
            {
                std::free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
            }
        }
        return perf_test::Work{iters, iters, iters, iters * size};
    });
}
