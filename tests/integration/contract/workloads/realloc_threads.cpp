#include "realloc_threads.h"

#include "itest_support.h"

#include <array>
#include <cstdlib>
#include <semaphore>
#include <thread>

namespace itest::workload
{

int RunReallocThreads()
{
    constexpr size_t kThreadCount = 4;
    constexpr size_t kTurnsPerThread = 1250;
    constexpr size_t kInitialSize = 89;
    constexpr size_t kSmallSize = 41;
    constexpr size_t kLargeSize = 2053;
    constexpr size_t kSizeStride = 37;

    auto* volatile allocate = &std::malloc;
    void* block = allocate(kInitialSize);
    ICHECK(block != nullptr, "the initial allocation failed");
    Blocks().Track(block, kInitialSize);

    // Ownership of block transfers at each semaphore release. Each caller
    // reallocates a block last handled by a different thread.
    struct Turn
    {
        std::binary_semaphore ready{0};
    };

    std::array<Turn, kThreadCount> turns;
    std::array<std::thread, kThreadCount> threads;
    for (size_t index = 0; index < threads.size(); ++index)
    {
        threads[index] = std::thread([index, &block, &turns] {
            auto* volatile resize = &std::realloc;
            for (size_t round = 0; round < kTurnsPerThread; ++round)
            {
                turns[index].ready.acquire();
                const size_t target = (index % 2 == 0 ? kLargeSize : kSmallSize) + index * kSizeStride;
                Blocks().Check(block);
                const auto old = Blocks().PrepareReallocation(block);
                void* resized = resize(block, target);
                ICHECK(resized != nullptr, "a thread's realloc failed");
                Blocks().Reallocated(old, resized, target);
                block = resized;
                turns[(index + 1) % kThreadCount].ready.release();
            }
        });
    }
    turns.front().ready.release();
    for (auto& thread : threads)
    {
        thread.join();
    }
    Blocks().Forget(block);
    std::free(block); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(Blocks().Count() == 0, "the realloc threads workload left tracked blocks behind");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
