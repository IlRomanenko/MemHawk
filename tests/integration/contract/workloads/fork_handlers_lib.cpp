#include "direct_block.h"
#include "fork_handlers.h"

#include <cstdint>
#include <pthread.h>

namespace
{

using itest::workload::DirectBlock;
using itest::workload::FailInLibrary;

constexpr size_t kBlockSize = 70000;
constexpr uint8_t kPattern = 0xB6;
constinit DirectBlock g_block;
unsigned int g_prepares = 0;
unsigned int g_parents = 0;
unsigned int g_children = 0;

void Prepare()
{
    if (g_block.data != nullptr)
    {
        FailInLibrary("fork_handlers: prepare found an unreleased block\n");
    }
    g_block = DirectBlock::Make(kBlockSize, kPattern);
    if (!g_block.Check())
    {
        FailInLibrary("fork_handlers: prepare could not allocate a patterned block\n");
    }
    ++g_prepares;
}

void Parent()
{
    if (!g_block.Release())
    {
        FailInLibrary("fork_handlers: parent could not verify the prepare block\n");
    }
    ++g_parents;
}

void Child()
{
    if (!g_block.Release())
    {
        FailInLibrary("fork_handlers: child could not verify the prepare block\n");
    }
    ++g_children;
}

[[gnu::constructor]] void RegisterHandlers()
{
    if (pthread_atfork(Prepare, Parent, Child) != 0)
    {
        FailInLibrary("fork_handlers: pthread_atfork failed\n");
    }
}

} // namespace

extern "C" [[gnu::visibility("default")]] bool CheckForkHandlerCounts(unsigned int prepares, unsigned int parents,
                                                                      unsigned int children)
{
    return g_block.data == nullptr && prepares == g_prepares && parents == g_parents && children == g_children;
}
