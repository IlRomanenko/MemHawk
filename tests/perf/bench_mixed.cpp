#include "common.h"

#include <bit>
#include <new>
#include <random>
#include <span>

namespace
{
constexpr std::size_t kSites = 16;
constexpr std::size_t kScheduleLength = 4096;

constexpr auto sites = perf_test::allocation_sites(std::make_index_sequence<kSites>{});

struct Request
{
    std::size_t site;
    std::size_t size;
    std::size_t slot;
};

using Schedule = std::array<Request, kScheduleLength>;

Schedule make_schedule(uint64_t seed, std::size_t minimum, std::size_t maximum, std::size_t live_cap)
{
    // Changing the live cap must leave the size and call-site sequences intact.
    std::mt19937_64 request_rng(seed);
    constexpr uint64_t slot_seed_mask = 0x9e3779b97f4a7c15ULL;
    std::mt19937_64 slot_rng(seed ^ slot_seed_mask);
    std::uniform_int_distribution order_distribution(std::bit_width(minimum) - 1, std::bit_width(maximum) - 1);
    std::uniform_int_distribution<std::size_t> site_distribution(0, kSites - 1);
    std::uniform_int_distribution<std::size_t> slot_distribution(0, live_cap - 1);
    Schedule schedule{};
    for (auto& request : schedule)
    {
        const std::size_t bucket = std::size_t{1} << order_distribution(request_rng);
        const auto low = std::max(minimum, bucket);
        const auto high = std::min(maximum, 2 * bucket - 1);
        std::uniform_int_distribution size_distribution(low, high);
        request = {
            .site = site_distribution(request_rng),
            .size = size_distribution(request_rng),
            .slot = slot_distribution(slot_rng),
        };
    }
    return schedule;
}
} // namespace

int main()
{
    const char* provider = perf_test::verify_allocator();
    const auto threads = perf_test::workers();
    const auto iters = perf_test::iterations(1ULL << 19);
    const auto live_cap = perf_test::env_uint<std::size_t>("LIVE_CAP", 4096, 1U << 20);
    const auto low = perf_test::env_uint<std::size_t>("MIN_SIZE", 8, perf_test::kMaxAllocationSize);
    const auto high = perf_test::env_uint<std::size_t>("MAX_SIZE", 65536, perf_test::kMaxAllocationSize);
    if (low > high)
    {
        perf_test::fail("MIN_SIZE must be at most MAX_SIZE");
    }

    const auto seed = perf_test::seed();
    const bool shared_schedule = perf_test::env_uint("SHARED_SCHEDULE", 0U, 1U, 0U) != 0;
    if (shared_schedule && iters % kScheduleLength != 0)
    {
        perf_test::fail("SHARED_SCHEDULE requires ITERS to be a multiple of 4096");
    }
    const auto schedule_count = shared_schedule ? 1U : threads;
    std::vector<Schedule> schedules;
    schedules.reserve(schedule_count);
    for (uint32_t i = 0; i < schedule_count; ++i)
    {
        schedules.push_back(make_schedule(seed ^ (uint64_t{i} << 32), low, high, live_cap));
    }

    // Separate slices even when a worker has only one live slot.
#ifdef __cpp_lib_hardware_interference_size
    constexpr auto cache_line_bytes = std::hardware_destructive_interference_size;
#else
    constexpr std::size_t cache_line_bytes = 128;
#endif
    constexpr auto padding = (cache_line_bytes + sizeof(void*) - 1) / sizeof(void*);
    const auto slot_stride = live_cap + padding;
    std::vector<void*> slots(threads * slot_stride, nullptr);
    perf_test::run_threads("mixed", provider, threads, iters, [&](uint32_t index) {
        const auto& schedule = schedules[shared_schedule ? 0 : index];
        const auto offset = shared_schedule ? kScheduleLength * index / threads : 0;
        const auto live = std::span{slots}.subspan(index * slot_stride, live_cap);
        uint64_t requested_bytes = 0;
        for (uint64_t i = 0; i < iters; ++i)
        {
            const auto& request = schedule[(i + offset) % kScheduleLength];
            void* ptr = sites[request.site](request.size);
            std::memset(ptr, 0, std::min<std::size_t>(request.size, 64));
            perf_test::do_not_optimize(ptr);
            auto& slot = live[request.slot];
            if (slot != nullptr)
            {
                std::free(slot); // NOLINT(cppcoreguidelines-no-malloc)
            }
            slot = ptr;
            requested_bytes += request.size;
        }
        for (void* ptr : live)
        {
            if (ptr != nullptr)
            {
                std::free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
            }
        }
        return perf_test::Work{iters, iters, iters, requested_bytes};
    });
}
