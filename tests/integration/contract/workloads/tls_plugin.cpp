#include "tls_plugin.h"

#include "itest_support.h"
#include "neighbours.h"

#include <array>
#include <cstdlib>
#include <dlfcn.h>
#include <latch>
#include <thread>

namespace itest::workload
{

int RunTlsPlugin()
{
    constexpr unsigned int kThreadCount = 8;
    const char* path = std::getenv("ITEST_TLS_PLUGIN");
    const bool havePath = path != nullptr && *path != '\0';
    ICHECK(havePath, "ITEST_TLS_PLUGIN must name the TLS plugin");
    void* handle = dlopen(path, RTLD_NOW); // NOLINT(clang-analyzer-optin.taint.GenericTaint)
    ICHECK(handle != nullptr, "dlopen of the TLS plugin failed");
    auto* touch = reinterpret_cast<bool (*)(TlsPluginCounts*)>(dlsym(handle, "TouchTlsPlugin"));
    ICHECK(touch != nullptr, "could not resolve the plugin's TLS entry point");

    TlsPluginCounts counts;
    std::latch touched(kThreadCount);
    std::latch allowExit(1);
    std::array<std::thread, kThreadCount> threads;
    neighbours::Allocate();

    for (auto& thread : threads)
    {
        thread = std::thread([&counts, &touched, &allowExit, touch] {
            ICHECK(touch(&counts), "the plugin TLS block lost its pattern while the handle was live");
            // After this point the thread has returned to the executable.
            touched.count_down();
            allowExit.wait();
        });
    }

    touched.wait();
    ICHECK(counts.constructed.load(std::memory_order_relaxed) == kThreadCount,
           "the plugin did not construct one TLS block per thread");
    ICHECK(dlclose(handle) == 0, "dlclose of the TLS plugin failed");
    ICHECK(counts.destroyed.load(std::memory_order_relaxed) == 0, "dlclose destroyed a live thread's TLS block");
    Blocks().CheckAll();
    allowExit.count_down();
    for (auto& thread : threads)
    {
        thread.join();
    }
    ICHECK(counts.destroyed.load(std::memory_order_relaxed) == kThreadCount,
           "thread exit did not run all plugin TLS destructors");
    neighbours::CheckAllAndFree();
    ICHECK(Blocks().Count() == 0, "the TLS plugin workload left tracked blocks behind");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
