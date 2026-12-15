#pragma once

#include "config.h"

#include <absl/base/attributes.h>
#include <absl/numeric/int128.h>
#include <boost/random/xoshiro.hpp>

#include <cstdint>
#include <optional>

namespace memhawk::sampling
{

constexpr uint32_t MinSampleIntervalBytes = 1;
constexpr uint32_t MinScalingCoef = 1;
constexpr uint32_t MaxScalingCoef = 10'000;

void Configure(const SamplingConfig& cfg);

double Weight(uint64_t size);

bool IsEnabled();
uint32_t GetEffectiveSamplingInterval();

// Configure should be called before creating Sampler
class GeometricDistributionSampler
{
public:
    constexpr explicit GeometricDistributionSampler() = default;

    explicit GeometricDistributionSampler(uint64_t seed);

    bool IsSelected(uint64_t size);

private:
    uint64_t Next();

    void Initialize(uint64_t seed);

private:
    uint64_t m_distanceToTheNextSampledByte{};
    std::optional<boost::random::xoshiro256d> m_rng;
};

struct ThreadSampler
{
    ABSL_CONST_INIT static thread_local GeometricDistributionSampler sampler;
};

template <typename T>
class ScaledCounter
{
public:
    constexpr ScaledCounter() = default;

    constexpr explicit ScaledCounter(T value) : m_value{value}
    {
    }

    constexpr static ScaledCounter FromScaledRaw(T value)
    {
        return ScaledCounter{value};
    }

    static ScaledCounter FromEstimate(double value);

    double Estimate() const;
    T Rounded() const;

    T ScaledRaw() const;

    ScaledCounter& operator+=(const ScaledCounter& rhs);
    ScaledCounter& operator-=(const ScaledCounter& rhs);

    constexpr auto operator<=>(const ScaledCounter& rhs) const noexcept = default;

private:
    T m_value{};
};

using ScaledInt64 = ScaledCounter<int64_t>;
using ScaledUInt64 = ScaledCounter<uint64_t>;
using ScaledUint128 = ScaledCounter<absl::uint128>;

} // namespace memhawk::sampling
