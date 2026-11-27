#include "dlopen_threads.h"

#include "itest_support.h"

#include <array>
#include <barrier>
#include <cstdlib>
#include <dlfcn.h>
#include <thread>

namespace itest::workload
{
namespace
{

constexpr size_t kLoaderCount = 4;
constexpr size_t kAllocatorCount = 4;
constexpr size_t kRounds = 200;
constexpr size_t kBaseSize = 257;
constexpr size_t kSizeRange = 79;
constexpr size_t kAllocationsPerRound = 3;

void LoadAndCheck(const char* path, size_t size)
{
    void* handle = dlopen(path, RTLD_NOW); // NOLINT(clang-analyzer-optin.taint.GenericTaint)
    ICHECK(handle != nullptr, "dlopen of the reusable plugin failed");
    auto* check = reinterpret_cast<bool (*)(size_t)>(dlsym(handle, "ReusablePluginCheck"));
    ICHECK(check != nullptr, "dlsym of the reusable plugin allocation check failed");
    ICHECK(check(size), "the loaded plugin did not preserve its blocks");
    ICHECK(dlclose(handle) == 0, "dlclose of the reusable plugin failed");
}

} // namespace

int RunDlopenThreads()
{
    const char* path = std::getenv("ITEST_REUSABLE_PLUGIN");
    const bool havePath = path != nullptr && *path != '\0';
    ICHECK(havePath, "ITEST_REUSABLE_PLUGIN must name the reusable plugin");
    std::barrier roundStart(static_cast<std::ptrdiff_t>(kLoaderCount + kAllocatorCount));
    std::array<std::thread, kLoaderCount> loaders;
    std::array<std::thread, kAllocatorCount> allocators;

    for (auto& loader : loaders)
    {
        loader = std::thread([&roundStart, path] {
            for (size_t round = 0; round < kRounds; ++round)
            {
                roundStart.arrive_and_wait();
                LoadAndCheck(path, kBaseSize + round % kSizeRange);
            }
        });
    }
    for (auto& allocator : allocators)
    {
        allocator = std::thread([&roundStart] {
            for (size_t round = 0; round < kRounds; ++round)
            {
                roundStart.arrive_and_wait();
                std::array<void*, kAllocationsPerRound> blocks{};
                for (size_t i = 0; i < blocks.size(); ++i)
                {
                    const size_t size = kBaseSize + i + round % kSizeRange;
                    auto* volatile allocate = &std::malloc;
                    blocks[i] = allocate(size);
                    ICHECK(blocks[i] != nullptr, "a concurrent allocation failed");
                    Blocks().Track(blocks[i], size);
                }
                for (void* block : blocks)
                {
                    Blocks().Forget(block);
                    std::free(block); // NOLINT(cppcoreguidelines-no-malloc)
                }
            }
        });
    }
    for (auto& loader : loaders)
    {
        loader.join();
    }
    for (auto& allocator : allocators)
    {
        allocator.join();
    }

    ICHECK(dlopen(path, RTLD_NOW | RTLD_NOLOAD) == nullptr, // NOLINT(clang-analyzer-optin.taint.GenericTaint)
           "the reusable plugin remained loaded");
    ICHECK(Blocks().Count() == 0, "the dlopen threads workload left tracked blocks behind");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
