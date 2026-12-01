#pragma once

#include <boost/container_hash/hash.hpp>

#include <cassert>
#include <compare> // IWYU pragma: export
#include <cstdint>
#include <limits>
#include <utility>

namespace memhawk
{
class SkippableTraceId;

class TraceId
{
    static constexpr uint32_t InternalFlagMask = 1UL << 30;
    static constexpr uint32_t SkippedFlagMask = 1UL << 31;
    static constexpr uint32_t InvalidTraceId = std::numeric_limits<uint32_t>::max();

public:
    struct InternalTag
    {
    };

    constexpr TraceId() = default;

    constexpr explicit TraceId(uint32_t value)
    {
        assert(value <= OverflowTraceId);
        m_value = value;
    }

    constexpr explicit TraceId(uint32_t value, InternalTag)
    {
        assert(value < OverflowTraceId);
        m_value = value | InternalFlagMask;
    }

    static constexpr TraceId Invalid()
    {
        TraceId value{};
        value.m_value = InvalidTraceId;
        return value;
    }

    constexpr uint32_t GetTraceId() const
    {
        assert(!IsInvalid() && !IsSkipped());
        return m_value & (~SkippedFlagMask);
    }

    constexpr uint32_t GetTraceId(InternalTag) const
    {
        assert(!IsInvalid() && !IsSkipped());
        assert(m_value & InternalFlagMask);
        return m_value & (~SkippedFlagMask) & (~InternalFlagMask);
    }

    constexpr bool IsInternal() const
    {
        return m_value & InternalFlagMask;
    }

    constexpr bool IsInvalid() const
    {
        return m_value == InvalidTraceId;
    }

    static constexpr uint32_t OverflowTraceId = InternalFlagMask - 1;

    auto operator<=>(const TraceId&) const noexcept = default;

    template <typename H>
    friend H AbslHashValue(H state, const TraceId& v)
    {
        return H::combine(std::move(state), v.m_value);
    }

private:
    friend class SkippableTraceId;

    constexpr void SetSkipped()
    {
        m_value |= SkippedFlagMask;
    }

    constexpr bool IsSkipped() const
    {
        return m_value & SkippedFlagMask;
    }

private:
    uint32_t m_value{};
};

static_assert(sizeof(TraceId) == sizeof(uint32_t), "TraceId size is not equal to uint32_t");
static_assert(alignof(TraceId) == alignof(uint32_t), "TraceId alignment is not equal to uint32_t");

} // namespace memhawk

namespace boost
{
template <>
struct hash<memhawk::TraceId>
{
    std::size_t operator()(memhawk::TraceId const& val) const
    {
        return boost::hash_value(val.GetTraceId());
    }
};
} // namespace boost
