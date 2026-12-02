#include "direct_block.h"
#include "exit_order.h"

#include <array>
#include <cstdint>

namespace
{

using itest::workload::DirectBlock;
using itest::workload::FailInLibrary;

constexpr size_t kStartupSize = 797;
constexpr uint8_t kStartupPattern = 0x4E;
constexpr uint8_t kFinalPattern = 0xD5;
constexpr std::array<size_t, 3> kFinalSizes{41, 1029, 16387};
constinit DirectBlock g_startupBlock;

[[gnu::constructor]] void AllocateAtStartup()
{
    g_startupBlock = DirectBlock::Make(kStartupSize, kStartupPattern);
    if (!g_startupBlock.Check())
    {
        FailInLibrary("exit_order: the needed library could not allocate its startup block\n");
    }
}

// An ELF destructor runs in the loader's finalization of this needed DSO.
[[gnu::destructor]] void AllocateAtShutdown()
{
    for (const size_t size : kFinalSizes)
    {
        auto block = DirectBlock::Make(size, kFinalPattern);
        if (!block.Release())
        {
            FailInLibrary("exit_order: a late allocation failed or changed its pattern\n");
        }
    }
    if (!g_startupBlock.Release())
    {
        FailInLibrary("exit_order: the startup block was corrupted before finalization\n");
    }

    constexpr char done[] = "exit_order: needed library finalized\n";
    if (write(STDOUT_FILENO, done, sizeof(done) - 1) != static_cast<ssize_t>(sizeof(done) - 1))
    {
        FailInLibrary("exit_order: could not report successful finalization\n");
    }
}

} // namespace

extern "C" [[gnu::visibility("default")]] bool ExitOrderLibraryReady()
{
    return g_startupBlock.Check();
}
