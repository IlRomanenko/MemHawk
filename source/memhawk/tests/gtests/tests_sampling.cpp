#include "config.h"
#include "sampling.h"

#include <gtest/gtest.h>

namespace memhawk::sampling
{

class SamplingFixture : public testing::Test
{
public:
    void EnableSampling(uint32_t bytesInterval, uint32_t scaling)
    {
        SamplingConfig cfg;
        cfg.Enabled = true;
        cfg.BytesInterval = bytesInterval;
        cfg.ScalingCoef = scaling;
        Configure(cfg);
    }

    void EnableSampling(uint32_t bytesInterval)
    {
        EnableSampling(bytesInterval, 512);
    }

    void EnableScaling(uint32_t scaling)
    {
        EnableSampling(512, scaling);
    }

    void DisableSampling()
    {
        SamplingConfig cfg;
        cfg.Enabled = false;
        Configure(cfg);
    }

    void TearDown() override
    {
        DisableSampling();
    }
};

TEST_F(SamplingFixture, InclusionProbabilityAcrossIndependentStreams)
{
    EnableSampling(64);
    // Fixed seeds make these statistical checks reproducible.
    for (uint64_t size : {0U, 1U, 16U, 64U, 1024U})
    {
        constexpr unsigned streams = 64;
        constexpr unsigned allocations = 2048;
        unsigned hits = 0;
        for (unsigned seed = 0; seed < streams; ++seed)
        {
            GeometricDistributionSampler sampler(seed * 0xd1342543de82ef95ULL);
            for (unsigned i = 0; i < allocations; ++i)
            {
                hits += sampler.IsSelected(size);
            }
        }
        const double p = 1 - std::pow(63.0 / 64, std::max<uint64_t>(1, size));
        const double mean = streams * allocations * p;
        EXPECT_NEAR(hits, mean, 6 * std::sqrt(mean * (1 - p)) + 1);
        EXPECT_NEAR(Weight(size) * p, 1.0, 1e-12);
    }
}

TEST_F(SamplingFixture, MinSampleIntervalBytes)
{
    EnableSampling(MinSampleIntervalBytes);
    GeometricDistributionSampler all(123);
    EXPECT_TRUE(all.IsSelected(0));
    EXPECT_TRUE(all.IsSelected(1));
    EXPECT_TRUE(all.IsSelected(UINT64_MAX));
    EXPECT_EQ(Weight(0), 1);
}

TEST_F(SamplingFixture, DisabledSampling)
{
    EnableSampling(1);
    GeometricDistributionSampler all(123);
    EXPECT_TRUE(all.IsSelected(0));
    EXPECT_TRUE(all.IsSelected(1));
    EXPECT_TRUE(all.IsSelected(UINT64_MAX));
    EXPECT_EQ(Weight(0), 1);
    EXPECT_EQ(Weight(1), 1);
}

TEST_F(SamplingFixture, ScaledCounter_KeepEstimate)
{
    constexpr auto Scaling = 512;
    EnableScaling(Scaling);
    const auto scaled = ScaledInt64::FromEstimate(0.5);
    EXPECT_EQ(scaled.Rounded(), 1);
    EXPECT_NEAR(scaled.Estimate(), 0.5, 1e-9);
    EXPECT_EQ(scaled.ScaledRaw(), Scaling / 2);
}

TEST_F(SamplingFixture, ScaledCounter_KeepScaledRaw)
{
    constexpr auto Scaling = 10;
    EnableScaling(Scaling);
    {
        const auto scaled = ScaledUInt64::FromScaledRaw(4);
        EXPECT_EQ(scaled.Rounded(), 0);
        EXPECT_EQ(scaled.ScaledRaw(), 4);
    }
    {
        const auto scaled = ScaledUInt64::FromScaledRaw(5);
        EXPECT_EQ(scaled.Rounded(), 1);
        EXPECT_EQ(scaled.ScaledRaw(), 5);
    }
}

TEST_F(SamplingFixture, ScaledCounter_Negative_CorrectRounding)
{
    constexpr auto Scaling = 10;
    EnableScaling(Scaling);
    {
        const auto scaled = ScaledInt64::FromScaledRaw(-4);
        EXPECT_EQ(scaled.Rounded(), 0);
        EXPECT_EQ(scaled.ScaledRaw(), -4);
    }
    {
        const auto scaled = ScaledInt64::FromScaledRaw(-5);
        EXPECT_EQ(scaled.Rounded(), -1);
        EXPECT_EQ(scaled.ScaledRaw(), -5);
    }
    {
        const auto scaled = ScaledInt64::FromScaledRaw(4);
        EXPECT_EQ(scaled.Rounded(), 0);
        EXPECT_EQ(scaled.ScaledRaw(), 4);
    }
    {
        const auto scaled = ScaledInt64::FromScaledRaw(5);
        EXPECT_EQ(scaled.Rounded(), 1);
        EXPECT_EQ(scaled.ScaledRaw(), 5);
    }
}

TEST_F(SamplingFixture, ScaledCounter_Algebraic)
{
    constexpr auto Scaling = 10;
    EnableScaling(Scaling);
    auto scaled = ScaledUInt64::FromScaledRaw(3);
    EXPECT_EQ(scaled.Rounded(), 0);
    EXPECT_EQ(scaled.ScaledRaw(), 3);

    scaled += ScaledUInt64::FromScaledRaw(4);
    EXPECT_EQ(scaled.Rounded(), 1);
    EXPECT_EQ(scaled.ScaledRaw(), 7);

    scaled -= ScaledUInt64::FromScaledRaw(5);
    EXPECT_EQ(scaled.Rounded(), 0);
    EXPECT_EQ(scaled.ScaledRaw(), 2);
}

TEST_F(SamplingFixture, ScaledCounter_ExactScale)
{
    constexpr auto Scaling = 1;
    EnableScaling(Scaling);
    auto scaled = ScaledUInt64::FromScaledRaw(42);
    EXPECT_EQ(scaled.Rounded(), 42);
    EXPECT_EQ(scaled.ScaledRaw(), 42);
    EXPECT_NEAR(scaled.Estimate(), 42, 1e-9);
}

} // namespace memhawk::sampling
