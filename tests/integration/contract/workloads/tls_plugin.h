#pragma once

#include <atomic>

namespace itest::workload
{

struct TlsPluginCounts
{
    std::atomic<unsigned int> constructed{0};
    std::atomic<unsigned int> destroyed{0};
};

int RunTlsPlugin();

} // namespace itest::workload
