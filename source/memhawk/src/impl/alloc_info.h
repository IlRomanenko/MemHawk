#pragma once

#include "sampling.h"
#include "trace_id.h"

namespace memhawk
{

struct AllocInfo
{
    // user requested size
    uint64_t size{};
    // offset from original pointer to user data segment
    uint32_t offset{};
    TraceId traceId;

    constexpr explicit AllocInfo(uint64_t ctrSize, uint32_t ctrOffset) : size(ctrSize), offset(ctrOffset), traceId(0)
    {
    }
};

class SkippableTraceId
{
public:
    constexpr static void SetSkipped(TraceId& traceId)
    {
        traceId.SetSkipped();
    }

    constexpr static bool IsSkipped(const TraceId& traceId)
    {
        return traceId.IsSkipped();
    }
};

class SkippableAllocInfo
    : public AllocInfo
    , private SkippableTraceId
{
public:
    constexpr explicit SkippableAllocInfo(uint64_t ctrSize, uint32_t ctrOffset) : AllocInfo(ctrSize, ctrOffset)
    {
    }

    constexpr bool IsSkipped() const
    {
        return SkippableTraceId::IsSkipped(AllocInfo::traceId);
    }

    constexpr void SetSkipped()
    {
        SkippableTraceId::SetSkipped(AllocInfo::traceId);
    }
};

static_assert(sizeof(SkippableAllocInfo) == sizeof(AllocInfo));
static_assert(alignof(SkippableAllocInfo) == alignof(AllocInfo));

} // namespace memhawk
