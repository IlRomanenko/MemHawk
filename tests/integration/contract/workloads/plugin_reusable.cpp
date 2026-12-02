#include "direct_block.h"

#include <cstdint>

namespace
{

using itest::workload::DirectBlock;
using itest::workload::FailInLibrary;

constexpr size_t kCanarySize = 629;
constexpr size_t kFinalSize = 1709;
constexpr uint8_t kCanaryPattern = 0x6B;
constexpr uint8_t kCallPattern = 0x3A;
constexpr uint8_t kFinalPattern = 0xE5;
constinit DirectBlock g_canary;

[[gnu::constructor]] void OpenPlugin()
{
    g_canary = DirectBlock::Make(kCanarySize, kCanaryPattern);
    if (!g_canary.Check())
    {
        FailInLibrary("dlopen_threads: the plugin constructor could not allocate a canary\n");
    }
}

[[gnu::destructor]] void ClosePlugin()
{
    auto finalBlock = DirectBlock::Make(kFinalSize, kFinalPattern);
    if (!finalBlock.Release() || !g_canary.Release())
    {
        FailInLibrary("dlopen_threads: a plugin block failed in the destructor\n");
    }
}

} // namespace

extern "C" [[gnu::visibility("default")]] bool ReusablePluginCheck(size_t size)
{
    auto block = DirectBlock::Make(size, kCallPattern);
    return block.Release() && g_canary.Check();
}
