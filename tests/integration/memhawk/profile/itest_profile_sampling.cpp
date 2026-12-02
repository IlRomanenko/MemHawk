#include "itest_support.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>

namespace
{
constexpr uint32_t SkippedFlag = 1U << 31;
// Each allocation is followed by a deliberately failing realloc and a successful one.
constexpr size_t kIterations = 2048;
constexpr size_t kFullSize = 24;
// The profiler keeps its counters in units of 1 / kScale, so that the weight of a single block
// loses little to rounding, and reports them rounded to whole numbers. The reference below keeps
// the same units, and the registration pins the profiler's scale, so the two can be compared exactly.
constexpr uint64_t kScale = 512;

bool IsSampled(const itest::Header& header)
{
    return (header.traceId & SkippedFlag) == 0;
}

itest::Header ReadAllocation(void* ptr, size_t size)
{
    const auto header = itest::RawHeaderOf(ptr);
    ICHECK(header.traceId != itest::kInvalidTraceId, "unexpected bootstrap allocation");
    ICHECK(header.size == size, "header must preserve the requested size");
    ICHECK(header.offset == itest::kHeaderOffset, "incorrect offset for ordinary allocation");
    ICHECK(IsSampled(header) == ((header.traceId & ~SkippedFlag) != 0), "skipped bit disagrees with workload trace ID");
    return header;
}

struct Ledger
{
    uint32_t id{};
    uint64_t totalUnits{}, totalBytes{};
    uint64_t liveUnits{}, liveBytes{}, liveOverhead{};
};

void Observe(std::array<Ledger, 8>& traces, const itest::Header& header, bool retained)
{
    if (!IsSampled(header))
    {
        return;
    }
    const auto id = header.traceId;
    const auto size = header.size;
    for (auto& trace : traces)
    {
        if (trace.id && trace.id != id)
        {
            continue;
        }
        trace.id = id;
        // Keep the reference calculation at higher precision than the profiler's.
        // NOLINTNEXTLINE(google-runtime-float)
        const long double probability = 1 - std::pow(31.L / 32, std::max<size_t>(1, size));
        const auto units = static_cast<uint64_t>(std::round(kScale / probability));
        const auto bytes = static_cast<uint64_t>(std::round(size / probability));
        trace.totalUnits += units;
        trace.totalBytes += bytes;
        if (retained)
        {
            trace.liveUnits += units;
            trace.liveBytes += bytes;
            trace.liveOverhead += static_cast<uint64_t>(std::round(itest::kHeaderOffset / probability));
        }
        return;
    }
    ICHECK(false, "unexpected number of application traces");
}
} // namespace

int main()
{
    itest::Init("itest_profile_sampling");
    auto* volatile allocate = &std::malloc;
    auto* volatile resize = &std::realloc;
    auto* volatile release = &std::free;
    std::array<Ledger, 8> traces{};
    std::array<void*, kIterations> blocks{};
    ICHECK(itest::HooksActive(), "missing MemHawk preload");
    unsigned transitions[2][2]{};
    bool sampledZeroSize = false;
    size_t sampledFull = 0;
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        const size_t first = i % 3 == 0 ? 0 : kFullSize;
        const size_t next = i % 2 == 0 ? 16 : 48;
        // Exercise sampling of zero-byte allocations as well as nonzero requests.
        // NOLINTNEXTLINE(clang-analyzer-optin.portability.UnixAPI)
        auto* p = allocate(first);
        ICHECK(p, "malloc failed");
        const auto old = ReadAllocation(p, first);
        sampledZeroSize |= first == 0 && IsSampled(old);
        if (first == kFullSize && IsSampled(old))
        {
            sampledFull++;
        }
        Observe(traces, old, false);
        ICHECK(!resize(p, std::numeric_limits<size_t>::max()), "oversize realloc succeeded");
        ICHECK(itest::RawHeaderOf(p).traceId == old.traceId, "failed realloc changed the packed trace ID");
        blocks[i] = resize(p, next);
        ICHECK(blocks[i], "realloc failed");
        const auto replacement = ReadAllocation(blocks[i], next);
        ++transitions[IsSampled(old)][IsSampled(replacement)];
        Observe(traces, replacement, i % 4 == 0);
    }
    ICHECK(sampledZeroSize, "no zero-byte allocation was sampled");
    // The ledger checks the weights conditional on selection. For the rate
    // check, a 24-byte request is selected with probability 1 - (31/32)^24.
    // Of 1365 such requests, about 728 are selected with a standard deviation
    // of 18.4. The bounds are nearly five standard deviations from the mean.
    constexpr size_t kFullRequests = kIterations - (kIterations + 2) / 3;
    constexpr size_t kSampledFullMin = 639;
    constexpr size_t kSampledFullMax = 815;
    if (sampledFull < kSampledFullMin || sampledFull > kSampledFullMax)
    {
        itest::FailFormatted(__FILE__, __LINE__,
                             "the sampler selected %zu of the %zu requests of %zu bytes, expected %zu to %zu",
                             sampledFull, kFullRequests, kFullSize, kSampledFullMin, kSampledFullMax);
    }
    for (const auto& row : transitions)
    {
        for (const auto count : row)
        {
            ICHECK(count > 0, "missing sampled realloc transition");
        }
    }
    std::thread consumer([&] {
        for (size_t i = 0; i < blocks.size(); ++i)
        {
            if (i % 4 != 0)
            {
                release(blocks[i]);
            }
        }
    });
    consumer.join();
    std::printf("SAMPLES");
    for (const auto& trace : traces)
    {
        if (trace.id)
        {
            std::printf(" %" PRIu32 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64, trace.id,
                        (trace.totalUnits + kScale / 2) / kScale, trace.totalBytes,
                        (trace.liveUnits + kScale / 2) / kScale, trace.liveBytes, trace.liveOverhead);
        }
    }
    std::puts("");
}
