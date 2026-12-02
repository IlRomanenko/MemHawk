// Blocks handed between threads.
//
// Drives the profiler's cross-thread paths: a block is allocated by one
// thread and freed by another through a static single-producer ring, a
// thread exits while its blocks are still alive and the main thread checks
// and frees them after the join, thread_local objects allocate and free from
// their destructors while the thread is being torn down, a detached thread
// frees half of the tracked blocks while the main thread keeps checking the
// other half, and a thread-specific-data destructor allocates and frees
// after the profiler has reclaimed the exiting thread's tracker.

#include "threads_handoff.h"

#include "itest_support.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <pthread.h>
#include <thread>

namespace itest::workload
{
namespace
{

// One: producer -> consumer through a static single-producer ring.
//
// The ring is fixed static storage with no heap inside; one producer and one
// consumer, so the two indexes are enough to make every hand-off explicit.
constexpr size_t kHandoffBlocks = 200;
constexpr size_t kRingCapacity = 256; // above kHandoffBlocks: the producer never waits

struct HandoffRing
{
    std::array<void*, kRingCapacity> slots{};
    std::atomic<size_t> head{0};
    std::atomic<size_t> tail{0};

    void Push(void* ptr)
    {
        const size_t tailNow = tail.load(std::memory_order_relaxed);
        size_t headNow = head.load(std::memory_order_acquire);
        while (tailNow - headNow >= kRingCapacity)
        {
            headNow = head.load(std::memory_order_acquire); // the consumer drains
        }
        slots[tailNow % kRingCapacity] = ptr;
        tail.store(tailNow + 1, std::memory_order_release);
    }

    void* Pop()
    {
        const size_t headNow = head.load(std::memory_order_relaxed);
        const size_t tailNow = tail.load(std::memory_order_acquire);
        if (headNow == tailNow)
        {
            return nullptr;
        }
        void* ptr = slots[headNow % kRingCapacity];
        head.store(headNow + 1, std::memory_order_release);
        return ptr;
    }
};

HandoffRing g_ring;
std::atomic<bool> g_producerDone{false};

void ProducerMain()
{
    for (size_t i = 0; i < kHandoffBlocks; i++)
    {
        const size_t size = 64U + i;
        void* ptr = malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc for a handed-off block returned nullptr");
        // the pattern must be in the block before the ring hands it over
        itest::Blocks().Track(ptr, size);
        g_ring.Push(ptr);
    }
    g_producerDone.store(true, std::memory_order_release);
}

void ConsumerMain(size_t& consumed)
{
    while (true)
    {
        // the done flag is read before the ring: once this thread sees it,
        // every ring store of the producer is visible to the reads below, so
        // an empty ring really is an empty ring
        const bool done = g_producerDone.load(std::memory_order_acquire);
        void* ptr = g_ring.Pop();
        if (ptr == nullptr)
        {
            if (done)
            {
                break;
            }
            continue; // spin: the producer hands over the next block
        }
        // Forget verifies, from the consumer thread, the pattern that the
        // producer thread filled
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
        consumed++;
    }
}

void HandoffThroughRingCase()
{
    size_t consumed = 0;
    std::thread producer(ProducerMain);
    std::thread consumer([&consumed] { ConsumerMain(consumed); });
    producer.join();
    consumer.join();
    ICHECK(consumed == kHandoffBlocks, "the consumer did not receive every handed-off block");
    ICHECK(itest::Blocks().Count() == 0, "the consumer did not free every handed-off block");
}

// Two: blocks that outlive their thread.
//
// The worker allocates and never frees; the main thread checks the blocks
// after the join and frees them from a thread that is not their own.
constexpr size_t kOrphanBlocks = 16;

void OrphanAllocMain(std::array<void*, kOrphanBlocks>& blocks)
{
    for (size_t i = 0; i < kOrphanBlocks; i++)
    {
        const size_t size = 48U + i * 16U;
        void* ptr = malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc for an orphan block returned nullptr");
        itest::Blocks().Track(ptr, size);
        blocks[i] = ptr;
    }
}

void OrphanBlocksCase()
{
    std::array<void*, kOrphanBlocks> blocks{};
    std::thread worker([&blocks] { OrphanAllocMain(blocks); });
    worker.join();

    ICHECK(itest::Blocks().Count() == kOrphanBlocks, "the worker did not leave every block in the ledger");
    // the thread that allocated the blocks is gone: the main thread still
    // sees their pattern, and whatever the suite's per-block check looks for
    itest::Blocks().CheckAll();
    for (void* ptr : blocks)
    {
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }
    ICHECK(itest::Blocks().Count() == 0, "the main thread did not free every orphan block");
}

// Three and four: thread_local objects that free from their destructors.
//
// The constructor allocates one block in the fresh thread, the destructor
// checks and frees it while the thread is being torn down. AllocatingPayload
// additionally allocates and frees kDtorAllocBlocks blocks from inside its
// destructor.
constexpr size_t kPayloadSize = 100;
constexpr size_t kPayloadThreads = 8;
constexpr size_t kDtorAllocBlocks = 4;

uint8_t* MallocTracked(size_t size)
{
    uint8_t* ptr = static_cast<uint8_t*>(malloc(size)); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(ptr != nullptr, "malloc for a payload block returned nullptr");
    itest::Blocks().Track(ptr, size);
    return ptr;
}

void FreeTracked(void* ptr)
{
    itest::Blocks().Check(ptr);
    itest::Blocks().Forget(ptr);
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
}

template <bool AllocInDtor>
class PayloadT
{
public:
    PayloadT()
    {
        m_block = MallocTracked(kPayloadSize);
        s_allocated.fetch_add(1, std::memory_order_relaxed);
    }

    ~PayloadT()
    {
        if constexpr (AllocInDtor)
        {
            for (size_t i = 0; i < kDtorAllocBlocks; i++)
            {
                FreeTracked(MallocTracked(kPayloadSize + i * 8U));
                s_dtorBlocks.fetch_add(1, std::memory_order_relaxed);
            }
        }
        FreeTracked(m_block);
        s_freed.fetch_add(1, std::memory_order_relaxed);
    }

    static constexpr bool AllocatesInDtor = AllocInDtor;

    static void ResetCounters()
    {
        s_allocated.store(0, std::memory_order_relaxed);
        s_freed.store(0, std::memory_order_relaxed);
        s_dtorBlocks.store(0, std::memory_order_relaxed);
    }

    static size_t Allocated()
    {
        return s_allocated.load(std::memory_order_relaxed);
    }

    static size_t Freed()
    {
        return s_freed.load(std::memory_order_relaxed);
    }

    static size_t DtorBlocks()
    {
        return s_dtorBlocks.load(std::memory_order_relaxed);
    }

private:
    uint8_t* m_block = nullptr;
    inline static std::atomic<size_t> s_allocated{0};
    inline static std::atomic<size_t> s_freed{0};
    inline static std::atomic<size_t> s_dtorBlocks{0};
};

using Payload = PayloadT<false>;
using AllocatingPayload = PayloadT<true>;

template <typename T>
void PayloadThreadMain()
{
    // constructed on the first pass in this thread, destroyed while the
    // thread is being torn down
    thread_local T payload;
    static_cast<void>(payload);
}

template <typename T>
void RunPayloadThreads()
{
    T::ResetCounters();
    const size_t before = itest::Blocks().Count();
    std::array<std::thread, kPayloadThreads> workers{};
    for (std::thread& worker : workers)
    {
        worker = std::thread(PayloadThreadMain<T>);
    }
    for (std::thread& worker : workers)
    {
        worker.join();
    }
    ICHECK(T::Allocated() == kPayloadThreads, "not every joined thread constructed its thread_local payload");
    ICHECK(T::Freed() == kPayloadThreads, "not every joined thread destroyed its thread_local payload");
    if constexpr (T::AllocatesInDtor)
    {
        ICHECK(T::DtorBlocks() == kPayloadThreads * kDtorAllocBlocks,
               "the payload destructors did not allocate and free their blocks");
    }
    ICHECK(itest::Blocks().Count() == before, "the destructors did not release every thread_local payload block");
}

// Five: a detached thread frees half of the tracked blocks while the main
// thread keeps checking the rest.
constexpr size_t kSharedBlocks = 100;
constexpr size_t kDetachedFrees = 50;
constexpr size_t kCheckAllRounds = 1000;

void DetachedFreeMain(const std::array<void*, kDetachedFrees>& blocks, std::atomic<bool>& done)
{
    for (void* ptr : blocks)
    {
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }
    done.store(true, std::memory_order_release);
}

void DetachedFreeRaceCase()
{
    std::array<void*, kSharedBlocks> blocks{};
    for (size_t i = 0; i < kSharedBlocks; i++)
    {
        const size_t size = 32U + i * 8U;
        void* ptr = malloc(size); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc for a shared block returned nullptr");
        itest::Blocks().Track(ptr, size);
        blocks[i] = ptr;
    }
    ICHECK(itest::Blocks().Count() == kSharedBlocks, "the ledger does not hold every shared block");

    std::array<void*, kDetachedFrees> forDetached{};
    for (size_t i = 0; i < kDetachedFrees; i++)
    {
        forDetached[i] = blocks[i * 2U]; // every second block belongs to the detached thread
    }

    std::atomic<bool> detachedDone{false};
    std::thread detached([&detachedDone, forDetached] { DetachedFreeMain(forDetached, detachedDone); });
    detached.detach();

    // every ledger operation takes the ledger's lock, so a block can turn
    // from live to freed between two rounds, which is not a failure
    for (size_t round = 0; round < kCheckAllRounds; round++)
    {
        itest::Blocks().CheckAll();
    }

    // a detached thread cannot be joined: wait for its flag, so no thread of
    // this test is left running when main returns
    while (!detachedDone.load(std::memory_order_acquire))
    {
        // spin
    }

    for (size_t i = 1; i < kSharedBlocks; i += 2)
    {
        itest::Blocks().Forget(blocks[i]);
        free(blocks[i]); // NOLINT(cppcoreguidelines-no-malloc)
    }
    ICHECK(itest::Blocks().Count() == 0, "the main thread did not free the rest of the shared blocks");
}

// Six: allocations and frees made from a thread-specific-data destructor.
//
// glibc runs a thread's TLS destructors first and its thread-specific-data
// destructors in a pass after that, so the key destructor is the last test
// code to run in the exiting thread: it releases the block the thread body
// handed over, and takes and releases fresh ones there. Why that window
// matters under the profiler is said where the profiler is known
// (memhawk/itest_threads_handoff.cpp).
constexpr size_t kKeyThreads = 8;

pthread_key_t g_payloadKey;
std::atomic<size_t> g_keyDestructorRuns{0};
std::atomic<size_t> g_keyDestructorBlocks{0};

void KeyDestructor(void* ptr)
{
    // the block the thread body handed over: check the pattern the thread
    // filled, release it, and drop it from the ledger
    FreeTracked(ptr);
    for (size_t i = 0; i < kDtorAllocBlocks; i++)
    {
        FreeTracked(MallocTracked(kPayloadSize + i * 8U));
        g_keyDestructorBlocks.fetch_add(1, std::memory_order_relaxed);
    }
    g_keyDestructorRuns.fetch_add(1, std::memory_order_relaxed);
}

void KeyThreadMain()
{
    uint8_t* block = MallocTracked(kPayloadSize);
    const int stored = pthread_setspecific(g_payloadKey, block);
    ICHECK(stored == 0, "pthread_setspecific failed");
    // returning: this thread's TLS destructors run first, then this key's
    // destructor, in the pass glibc runs after them
}

void KeyDestructorCase()
{
    const int created = pthread_key_create(&g_payloadKey, KeyDestructor);
    ICHECK(created == 0, "pthread_key_create failed");

    g_keyDestructorRuns.store(0, std::memory_order_relaxed);
    g_keyDestructorBlocks.store(0, std::memory_order_relaxed);
    const size_t before = itest::Blocks().Count();

    std::array<std::thread, kKeyThreads> workers{};
    for (std::thread& worker : workers)
    {
        worker = std::thread(KeyThreadMain);
    }
    for (std::thread& worker : workers)
    {
        worker.join();
    }
    const int deleted = pthread_key_delete(g_payloadKey);
    ICHECK(deleted == 0, "pthread_key_delete failed");

    ICHECK(g_keyDestructorRuns.load() == kKeyThreads,
           "not every joined thread ran its thread-specific-data destructor");
    ICHECK(g_keyDestructorBlocks.load() == kKeyThreads * kDtorAllocBlocks,
           "the thread-specific-data destructors did not allocate and free their blocks");
    ICHECK(itest::Blocks().Count() == before, "the destructors did not release every thread-specific-data block");
}

} // namespace

int RunThreadsHandoff()
{
    HandoffThroughRingCase();
    OrphanBlocksCase();
    RunPayloadThreads<Payload>();
    RunPayloadThreads<AllocatingPayload>();
    DetachedFreeRaceCase();
    KeyDestructorCase();

    ICHECK(itest::Blocks().Count() == 0, "the ledger is not empty at the end");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
