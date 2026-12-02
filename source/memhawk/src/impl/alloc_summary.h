#pragma once

#include "alloc_info.h"
#include "macros.h"
#include "sampling.h"

#include <cstdint>

namespace memhawk
{

struct ScaledAllocInfo
{
    uint64_t size{};
    uint64_t overhead{};
    sampling::ScaledUInt64 count;

    explicit ScaledAllocInfo(const AllocInfo& info)
    {
        // optimize hot path for exact counter
        if (unlikely(sampling::IsEnabled()))
        {
            const auto weight = sampling::Weight(info.size);
            size = static_cast<uint64_t>(std::round(static_cast<double>(info.size) * weight));
            overhead = static_cast<uint64_t>(std::round(static_cast<double>(info.offset) * weight));
            count = sampling::ScaledUInt64::FromEstimate(weight);
            return;
        }
        size = info.size;
        overhead = info.offset;
        count = sampling::ScaledUInt64::FromScaledRaw(1);
    }
};

struct AllocSummary
{
    // signed integers, because we can track deallocation of pointer,
    // that was allocated in another thread
    int64_t size{};
    int64_t overhead{};
    sampling::ScaledInt64 active;

    // total allocations
    sampling::ScaledUInt64 totalCount;
    uint64_t totalBytes{};

    AllocSummary() = default;
    ~AllocSummary() = default;

    constexpr AllocSummary(int64_t ctrSize, int64_t ctrOverhead, int64_t ctrActive, uint64_t ctrTotalCount,
                           uint64_t ctrTotalBytes)
        : size{ctrSize}
        , overhead{ctrOverhead}
        , active{sampling::ScaledInt64::FromScaledRaw(ctrActive)}
        , totalCount{sampling::ScaledUInt64::FromScaledRaw(ctrTotalCount)}
        , totalBytes{ctrTotalBytes}
    {
    }

    AllocSummary& operator+=(const AllocSummary& rhs) noexcept
    {
        size += rhs.size;
        overhead += rhs.overhead;
        active += rhs.active;
        totalCount += rhs.totalCount;
        totalBytes += rhs.totalBytes;
        return *this;
    }

    AllocSummary& operator+=(const ScaledAllocInfo& rhs) noexcept
    {
        size += static_cast<int64_t>(rhs.size);
        overhead += static_cast<int64_t>(rhs.overhead);
        active += sampling::ScaledInt64::FromScaledRaw(static_cast<int64_t>(rhs.count.ScaledRaw()));
        totalCount += rhs.count;
        totalBytes += rhs.size;
        return *this;
    }

    AllocSummary& operator-=(const ScaledAllocInfo& rhs) noexcept
    {
        size -= static_cast<int64_t>(rhs.size);
        overhead -= static_cast<int64_t>(rhs.overhead);
        active -= sampling::ScaledInt64::FromScaledRaw(static_cast<int64_t>(rhs.count.ScaledRaw()));
        // don't change total
        return *this;
    }
};

} // namespace memhawk
