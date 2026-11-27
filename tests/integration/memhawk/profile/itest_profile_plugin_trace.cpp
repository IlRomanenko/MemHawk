#include "itest_support.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <string_view>

int main(int argc, char* argv[])
{
    itest::Init("itest_profile_plugin_trace");
    itest::CheckMode(itest::Mode::Preload);
    ICHECK(argc == 2, "expected a plugin load scenario");
    const std::string_view scenario = argv[1];
    const bool validScenario = scenario == "loaded" || scenario == "unloaded";
    ICHECK(validScenario, "expected the loaded or unloaded scenario");

    void* plugin = dlopen(ITEST_PROFILE_PLUGIN, RTLD_NOW | RTLD_LOCAL);
    ICHECK(plugin != nullptr, "could not load the allocation plugin");
    const auto allocate = reinterpret_cast<void* (*)(size_t)>(dlsym(plugin, "itest_plugin_alloc"));
    ICHECK(allocate != nullptr, "could not resolve the plugin allocation function");
    constexpr size_t kLiveBytes = size_t{1} << 20U;
    void* block = allocate(kLiveBytes);
    ICHECK(block != nullptr, "could not allocate the plugin block");
    itest::Blocks().Track(block, kLiveBytes);
    const auto trace = itest::HeaderOf(block).traceId;

    if (scenario == "unloaded")
    {
        ICHECK(dlclose(plugin) == 0, "could not close the allocation plugin");
        ICHECK(dlopen(ITEST_PROFILE_PLUGIN, RTLD_NOW | RTLD_NOLOAD) == nullptr, "the plugin is still loaded");
    }

    itest::Blocks().Check(block);
    std::printf("PLUGIN_TRACE %" PRIu32 "\n", trace);
    return EXIT_SUCCESS;
}
