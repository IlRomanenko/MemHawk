// dlopen/dlsym workload.
//
// Loads a plugin (plugin.cpp) whose constructor allocates through the
// allocator entry points while the loader itself allocates and frees around
// it, uses the plugin from several threads, hands blocks from one thread to
// another through the plugin, looks symbols up (existing,
// missing, in the main program), triggers failed dlopen calls, and closes the
// plugin again. The last close runs the plugin's destructor, which frees the
// constructor's blocks, allocates and frees two more, and leaves a marker line
// the test reads after the close. Thirty tracked blocks surround the whole
// sequence and thirty more follow the close, so damage to the test's own heap
// state is seen.

#include "dlopen.h"

#include "itest_support.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace itest::workload
{
namespace
{

// The plugin's entry points, resolved with dlsym after the load. The types
// spell `unsigned long` like the plugin's exported signatures do.
using InitCountFn = unsigned long (*)(); // NOLINT(google-runtime-int)
using AllocFn = void* (*)(size_t);
using FreeFn = void (*)(void*);
using TlsBumpFn = unsigned long (*)(unsigned long); // NOLINT(google-runtime-int)
using CanariesOkFn = int (*)();

// The line the plugin's destructor writes into ITEST_PLUGIN_MARKER. Mirrors
// kMarkerLine in plugin.cpp, which cannot share a header with this test.
constexpr char kPluginMarkerLine[] = "itest_plugin destructor ran\n";

// The marker file of the plugin destructor: it lives next to the plugin and
// its name ends in the process id, so it cannot collide with another run's.
// Returns false when the plugin path does not leave room for the marker name.
bool BuildMarkerPath(std::string_view pluginPath, char (&markerPath)[512])
{
    // the directory is everything up to and including the last slash; without one, npos + 1 wraps to 0
    const size_t dirLen = pluginPath.find_last_of('/') + 1;
    if (dirLen + 48U > sizeof(markerPath))
    {
        return false;
    }
    std::memcpy(markerPath, pluginPath.data(), dirLen);
    const int nameLen = std::snprintf(markerPath + dirLen, sizeof(markerPath) - dirLen, "itest_plugin_marker_%d",
                                      static_cast<int>(getpid()));
    return nameLen > 0 && dirLen + static_cast<size_t>(nameLen) < sizeof(markerPath);
}

struct PluginApi
{
    InitCountFn initCount = nullptr;
    AllocFn alloc = nullptr;
    FreeFn freeFn = nullptr;
    TlsBumpFn tlsBump = nullptr;
    CanariesOkFn canariesOk = nullptr;
};

// Fails, naming the dlerror() text: for every dlopen/dlsym call that must
// succeed. dlerror() must be called directly after the failed call.
[[noreturn]] void FailWithDlError(std::string_view what, std::string_view detail)
{
    const char* error = dlerror();
    char message[256];
    // %.*s with each view's own length: a view need not be terminated.
    std::snprintf(message, sizeof(message), "%.*s (%.*s): %s", static_cast<int>(what.size()), what.data(),
                  static_cast<int>(detail.size()), detail.data(),
                  error != nullptr ? error : "dlerror() reported nothing");
    itest::Fail(message, __FILE__, __LINE__);
}

template <typename Signature>
Signature SymbolOrDie(void* handle, const char* name)
{
    // clear a stale error, so a null result below is really a miss
    static_cast<void>(dlerror());
    void* symbol = dlsym(handle, name);
    if (symbol == nullptr)
    {
        FailWithDlError("dlsym did not resolve the symbol", name);
    }
    return reinterpret_cast<Signature>(symbol);
}

PluginApi ResolvePlugin(void* handle)
{
    PluginApi api;
    api.initCount = SymbolOrDie<InitCountFn>(handle, "itest_plugin_init_count");
    api.alloc = SymbolOrDie<AllocFn>(handle, "itest_plugin_alloc");
    api.freeFn = SymbolOrDie<FreeFn>(handle, "itest_plugin_free");
    api.tlsBump = SymbolOrDie<TlsBumpFn>(handle, "itest_plugin_tls_bump");
    api.canariesOk = SymbolOrDie<CanariesOkFn>(handle, "itest_plugin_canaries_ok");
    return api;
}

// Thirty tracked blocks that live across the dlopen/close sequence (and
// thirty more that follow it): the loader's own allocations must not damage
// them.
constexpr size_t kNeighbourCount = 30;
using Neighbours = std::array<void*, kNeighbourCount>;

void AllocateNeighbours(Neighbours& blocks)
{
    const size_t before = itest::Blocks().Count();
    for (size_t i = 0; i < kNeighbourCount; i++)
    {
        const size_t size = 16U + i * 53U;
        void* ptr = malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc for a neighbour block returned nullptr");
        itest::Blocks().Track(ptr, size);
        blocks[i] = ptr;
    }
    ICHECK(itest::Blocks().Count() == before + kNeighbourCount, "the ledger does not hold every neighbour block");
    itest::Blocks().CheckAll();
}

void FreeNeighbours(const Neighbours& blocks)
{
    for (void* ptr : blocks)
    {
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }
    itest::Blocks().CheckAll();
}

// Four threads, one hundred rounds each: the dynamic TLS variable starts at
// zero on every fresh thread, so the bump round must return exactly the round
// number, and each round allocates and frees one block inside the plugin.
constexpr size_t kThreadCount = 4;
constexpr size_t kRoundsPerThread = 100;

void RunPluginThreads(const PluginApi& api)
{
    std::array<bool, kThreadCount> ok{};
    std::array<std::thread, kThreadCount> workers{};
    for (size_t t = 0; t < kThreadCount; t++)
    {
        workers[t] = std::thread([&api, &ok, t]() {
            for (size_t round = 1; round <= kRoundsPerThread; round++)
            {
                if (api.tlsBump(1UL) != round)
                {
                    return;
                }
                void* ptr = api.alloc(64U + round);
                if (ptr == nullptr)
                {
                    return;
                }
                api.freeFn(ptr);
            }
            ok[t] = true;
        });
    }
    for (std::thread& worker : workers)
    {
        worker.join();
    }
    bool allOk = true;
    for (const bool threadOk : ok)
    {
        allOk = allOk && threadOk;
    }
    ICHECK(allOk, "a plugin thread saw a wrong tls value or a failed allocation");
}

// Blocks that cross threads inside the plugin: every thread allocates
// kCrossBlocksPerThread blocks through itest_plugin_alloc and publishes the
// pointers. A counter is the barrier — a thread that has seen it reach the
// thread count sees every other thread's pointers — and after it each thread
// frees the blocks of another thread through itest_plugin_free, which checks
// over here the pattern that was filled over there. No sleeps, no heap: the
// pointers live in a static-size array and the plugin keeps its blocks in a
// fixed table.
constexpr size_t kCrossBlocksPerThread = 8;

void RunPluginCrossThread(const PluginApi& api)
{
    std::array<std::array<void*, kCrossBlocksPerThread>, kThreadCount> published{};
    std::atomic<size_t> ready{0};
    std::array<bool, kThreadCount> ok{};
    std::array<std::thread, kThreadCount> workers{};
    for (size_t t = 0; t < kThreadCount; t++)
    {
        workers[t] = std::thread([&api, &published, &ready, &ok, t]() {
            bool allocated = true;
            for (size_t i = 0; i < kCrossBlocksPerThread; i++)
            {
                void* ptr = api.alloc(80U + t * 16U + i);
                allocated = allocated && ptr != nullptr;
                published[t][i] = ptr;
            }
            // release: the pointers stored above are visible to whoever sees the count
            ready.fetch_add(1, std::memory_order_release);
            // the barrier; a thread that could not allocate still reaches it,
            // and itest_plugin_free ignores a null pointer
            while (ready.load(std::memory_order_acquire) < kThreadCount)
            {
                // spin
            }
            // the blocks of the next thread: allocated and filled there, checked and released here
            for (void* ptr : published[(t + 1) % kThreadCount])
            {
                api.freeFn(ptr);
            }
            ok[t] = allocated;
        });
    }
    for (std::thread& worker : workers)
    {
        worker.join();
    }
    bool allOk = true;
    for (const bool threadOk : ok)
    {
        allOk = allOk && threadOk;
    }
    ICHECK(allOk, "a plugin thread could not allocate every one of its cross-thread blocks");
    itest::Blocks().CheckAll();
}

} // namespace

int RunDlopen()
{
    const char* pluginEnvPath = std::getenv("ITEST_PLUGIN");
    const char* pluginBadEnvPath = std::getenv("ITEST_PLUGIN_BAD");
    ICHECK(pluginEnvPath != nullptr, "ITEST_PLUGIN is not set");
    ICHECK(pluginBadEnvPath != nullptr, "ITEST_PLUGIN_BAD is not set");

    // copies of the two paths: setenv() below may invalidate the pointers
    // getenv() returned, and every use below must see stable strings
    char pluginPath[512];
    char pluginBadPath[512];
    const int pluginPathLen = std::snprintf(pluginPath, sizeof(pluginPath), "%s", pluginEnvPath);
    const int pluginBadPathLen = std::snprintf(pluginBadPath, sizeof(pluginBadPath), "%s", pluginBadEnvPath);
    const bool pathsCopied = pluginPathLen > 0 && static_cast<size_t>(pluginPathLen) < sizeof(pluginPath) &&
                             pluginBadPathLen > 0 && static_cast<size_t>(pluginBadPathLen) < sizeof(pluginBadPath);
    ICHECK(pathsCopied, "a plugin path from the environment did not fit");

    // the destructor's marker file: set before the first dlopen, read and
    // removed after the last dlclose
    char markerPath[512] = {};
    ICHECK(BuildMarkerPath(pluginPath, markerPath), "the plugin path did not leave room for the marker path");
    ICHECK(setenv("ITEST_PLUGIN_MARKER", markerPath, 1) == 0, "setenv(ITEST_PLUGIN_MARKER) failed");
    // a leftover file of an earlier run with the same pid must not pass as
    // this run's marker
    static_cast<void>(std::remove(markerPath));

    Neighbours before{};
    AllocateNeighbours(before);

    // the load runs the plugin constructor inside the loader; the path comes
    // from the registration's environment, which is exactly what dlopen is for
    void* handle = dlopen(pluginPath, RTLD_NOW); // NOLINT(clang-analyzer-optin.taint.GenericTaint)
    if (handle == nullptr)
    {
        FailWithDlError("dlopen of the plugin failed", pluginPath);
    }
    const PluginApi api = ResolvePlugin(handle);
    ICHECK(api.initCount() == 1UL, "the plugin constructor did not run exactly once");
    ICHECK(api.canariesOk() == 1, "the canary blocks lost their pattern right after the load");

    ICHECK(api.tlsBump(5UL) == 5UL, "the plugin's __thread variable did not start at zero on the main thread");
    RunPluginThreads(api);
    RunPluginCrossThread(api);

    ICHECK(dlsym(handle, "itest_plugin_alloc") != nullptr, "dlsym did not find itest_plugin_alloc");
    ICHECK(dlsym(handle, "missing_symbol") == nullptr, "dlsym found a symbol the plugin does not define");
    ICHECK(dlerror() != nullptr, "the failed dlsym did not set an error message");
    ICHECK(dlerror() == nullptr, "dlerror() did not clear its error after reporting it");

    // the main program's own handle resolves the interposed malloc
    void* mainHandle = dlopen(nullptr, RTLD_NOW);
    if (mainHandle == nullptr)
    {
        FailWithDlError("dlopen(nullptr, RTLD_NOW) failed", "nullptr");
    }
    ICHECK(dlsym(mainHandle, "malloc") != nullptr, "dlsym on the main program's handle did not find malloc");

    ICHECK(dlopen("/nonexistent/itest.so", RTLD_NOW) == nullptr, "dlopen of a nonexistent path succeeded");
    ICHECK(dlerror() != nullptr, "the failed dlopen did not set an error message");

    ICHECK(dlopen(pluginBadPath, RTLD_NOW) == nullptr, // NOLINT(clang-analyzer-optin.taint.GenericTaint)
           "dlopen of the bad plugin succeeded");
    ICHECK(dlerror() != nullptr, "the failed dlopen of the bad plugin did not set an error message");

    // the second load only bumps the reference count: no second constructor
    void* second = dlopen(pluginPath, RTLD_NOW); // NOLINT(clang-analyzer-optin.taint.GenericTaint)
    if (second == nullptr)
    {
        FailWithDlError("the second dlopen of the plugin failed", pluginPath);
    }
    ICHECK(api.initCount() == 1UL, "the second dlopen ran the plugin constructor again");
    ICHECK(api.canariesOk() == 1, "the canary blocks lost their pattern during the loads");

    ICHECK(dlclose(second) == 0, "the first dlclose failed");
    ICHECK(dlclose(handle) == 0, "the second dlclose failed");
    itest::Blocks().CheckAll();

    // the last dlclose ran the plugin's destructor, which wrote its marker
    // line; read it, check it, and remove the file before failing so nothing
    // is left behind
    FILE* marker = std::fopen(markerPath, "rbe");
    ICHECK(marker != nullptr, "the plugin destructor did not leave its marker file");
    char markerLine[64] = {};
    const size_t markerRead = std::fread(markerLine, 1, sizeof(markerLine) - 1, marker);
    ICHECK(std::fclose(marker) == 0, "fclose on the marker file failed");
    const bool markerHoldsTheLine =
        markerRead == std::strlen(kPluginMarkerLine) && std::strcmp(markerLine, kPluginMarkerLine) == 0;
    const int markerRemoved = std::remove(markerPath);
    ICHECK(markerHoldsTheLine, "the marker file does not hold exactly the destructor's line");
    ICHECK(markerRemoved == 0, "removing the marker file failed");

    Neighbours after{};
    AllocateNeighbours(after);
    FreeNeighbours(before);
    FreeNeighbours(after);
    ICHECK(itest::Blocks().Count() == 0, "the ledger is not empty at the end");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
