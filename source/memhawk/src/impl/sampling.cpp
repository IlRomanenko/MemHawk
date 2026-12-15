#include "sampling.h"

#include "macros.h"

#include <absl/base/attributes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace memhawk::sampling
{
ABSL_CONST_INIT thread_local GeometricDistributionSampler ThreadSampler::sampler{};
ABSL_CONST_INIT static uint64_t gl_rngBaseSeed{};
ABSL_CONST_INIT static std::atomic<uint64_t> gl_rngSequence{};

struct Config
{
    uint32_t scalingCoef{1};
    uint32_t sampleIntervalBytes{1}; // R
    double samplingProbability{1.0}; // p = 1 / R
    double logMissProbability{0};    // log (1 - p)
};

inline static Config gl_config{};

void Configure(const SamplingConfig& cfg)
{
    // disabled sampling or sampling each bytes is equal to exact profiling
    if (!*cfg.Enabled || *cfg.BytesInterval <= MinSampleIntervalBytes)
    {
        gl_config.scalingCoef = 1;
        gl_config.sampleIntervalBytes = 0;
        gl_config.samplingProbability = 1;
        gl_config.logMissProbability = 0;
        return;
    }
    // initialise base seed
    gl_rngBaseSeed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());

    gl_config.scalingCoef = *cfg.ScalingCoef;
    gl_config.sampleIntervalBytes = *cfg.BytesInterval;
    gl_config.samplingProbability = 1.0 / gl_config.sampleIntervalBytes;
    gl_config.logMissProbability = std::log1p(-gl_config.samplingProbability);
}

ABSL_ATTRIBUTE_ALWAYS_INLINE bool IsEnabled()
{
    return gl_config.sampleIntervalBytes > MinSampleIntervalBytes;
}

ABSL_ATTRIBUTE_ALWAYS_INLINE uint32_t GetEffectiveSamplingInterval()
{
    return gl_config.sampleIntervalBytes;
}

ABSL_ATTRIBUTE_ALWAYS_INLINE double Weight(uint64_t size)
{
    if (!IsEnabled())
    {
        return 1.0;
    }
    size = std::max(size, 1UL);
    // e^{s * ln(1 - p)} - 1 = -1 + (1 - p)^{s}
    const auto value = std::expm1(static_cast<double>(size) * gl_config.logMissProbability);
    // 1 / (1 - (1 - p)^{s})
    return -1.0 / value;
}

uint64_t GetSeed()
{
    uint64_t seed = 0;
    do
    {
        seed = gl_rngBaseSeed ^ gl_rngSequence.fetch_add(1);
    } while (!seed);
    return seed;
}

GeometricDistributionSampler::GeometricDistributionSampler(uint64_t seed)
{
    Initialize(seed);
}

void GeometricDistributionSampler::Initialize(uint64_t seed)
{
    // creating and seeding rng
    m_rng.emplace(seed);
    m_distanceToTheNextSampledByte = Next();
}

bool GeometricDistributionSampler::IsSelected(uint64_t size)
{
    if (!IsEnabled())
    {
        return true;
    }
    size = std::max(size, 1UL);
    if (unlikely(!m_rng))
    {
        Initialize(GetSeed());
    }
    if (size < m_distanceToTheNextSampledByte)
    {
        // possible due to memorylessness of the geometric distribution
        m_distanceToTheNextSampledByte -= size;
        return false;
    }
    m_distanceToTheNextSampledByte = Next();
    return true;
}

uint64_t GeometricDistributionSampler::Next()
{
    if (!IsEnabled())
    {
        return 0;
    }
    // uniform on [0, 1)
    const double value = m_rng->next(); // NOLINT(bugprone-unchecked-optional-access)
    // geometric distribution
    // estimating distance by using inverse cdf
    // d = 1 + floor(log(1 - value) / log(1 - p))
    return 1 + static_cast<uint64_t>(std::log1p(-value) / gl_config.logMissProbability);
}

template <typename T>
ScaledCounter<T> ScaledCounter<T>::FromEstimate(double value)
{
    return ScaledCounter{static_cast<T>(std::round(value * gl_config.scalingCoef))};
}

template <typename T>
double ScaledCounter<T>::Estimate() const
{
    return static_cast<double>(m_value) / gl_config.scalingCoef;
}

template <typename T>
T ScaledCounter<T>::Rounded() const
{
    if (gl_config.scalingCoef == 1)
    {
        return m_value;
    }
    const auto remainder = m_value % gl_config.scalingCoef;
    const auto result = m_value / gl_config.scalingCoef;
    const auto halfScale = (gl_config.scalingCoef + 1) / 2; // +1 for odd scaling
    if constexpr (std::is_signed_v<T>)
    {
        if (remainder <= -static_cast<int64_t>(halfScale))
        {
            return result - 1;
        }
    }
    return result + (remainder >= halfScale ? 1 : 0);
}

template <typename T>
T ScaledCounter<T>::ScaledRaw() const
{
    return m_value;
}

template <typename T>
ScaledCounter<T>& ScaledCounter<T>::operator+=(const ScaledCounter<T>& rhs)
{
    m_value += rhs.m_value;
    return *this;
}

template <typename T>
ScaledCounter<T>& ScaledCounter<T>::operator-=(const ScaledCounter<T>& rhs)
{
    m_value -= rhs.m_value;
    return *this;
}

template class ScaledCounter<int64_t>;
template class ScaledCounter<uint64_t>;
template class ScaledCounter<absl::uint128>;

} // namespace memhawk::sampling
