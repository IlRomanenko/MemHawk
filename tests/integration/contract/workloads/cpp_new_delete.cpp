// C++ allocation forms and the standard library's own allocations.
//
// Every operator new/delete flavour libmemhawk replaces is exercised against
// the ledger: a block from a new-expression is registered with the alignment
// its type requires, alignof(T), and has to pass the ledger's checks and the
// suite's per-block check, which in the profiler suite covers the header and
// its offset; and every delete form must release the block again. The
// throwing and the oversized cases cover the failure paths, and the standard
// library cases run allocations the library performs on its own through the
// same wrappers.
//
// Nine of the twenty forms in source/memhawk/src/overrides-libc.h are reached
// by no new-expression: at -O3 every typed delete is the sized form, and
// nothing writes a nothrow scalar new. CheckDirectFormsCase calls them.

#include "cpp_new_delete.h"

#include "itest_support.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace itest::workload
{
namespace
{

// The payload types: Bytes57 keeps the ordinary 16-byte header offset, A64
// and A4096 exercise the aligned families. All three are trivially
// destructible, so an array of them carries no cookie and the elements start
// right behind the header.
struct Bytes57
{
    unsigned char b[57];
};

struct alignas(64) A64
{
    unsigned char b[100];
};

struct alignas(4096) A4096
{
    unsigned char b[9];
};

// Tracks the block a new-expression returned for T, registered with T's own
// alignment: the ledger checks that alignment, and the suite's per-block
// check does with it what it knows - in the profiler suite, the offset the
// header must carry. Only for trivially destructible T: an array of a type
// with a non-trivial destructor keeps a cookie in front of its elements,
// which a check that reads the bytes before the block would take for
// something else.
template <typename T>
void TrackNewBlock(void* ptr, size_t size)
{
    itest::Blocks().Track(ptr, size, alignof(T));
}

// Fills its bytes with a pattern on construction and verifies them on
// destruction, counting both events: the array cases must show that new[] and
// delete[] construct and destroy exactly the promised elements, also when
// unwinding tears a half-built object down.
class Guarded
{
public:
    Guarded()
    {
        itest::detail::FillPattern(m_data, sizeof(m_data), itest::detail::SeedOf(this));
        s_constructed++;
    }

    ~Guarded()
    {
        size_t mismatch = 0;
        if (!itest::detail::PatternMatches(m_data, sizeof(m_data), itest::detail::SeedOf(this), &mismatch))
        {
            itest::FailFormatted(__FILE__, __LINE__, "the Guarded object at %p lost its pattern: byte %zu differs",
                                 static_cast<void*>(this), mismatch);
        }
        s_destroyed++;
    }

    static void ResetCounters()
    {
        s_constructed = 0;
        s_destroyed = 0;
    }

    static size_t Constructed() { return s_constructed; }

    static size_t Destroyed() { return s_destroyed; }

private:
    unsigned char m_data[61] = {};
    inline static size_t s_constructed = 0;
    inline static size_t s_destroyed = 0;
};

// The constructor throws after operator new handed out the block: the
// compiler's cleanup must release that block, and the fully constructed
// Guarded member must be destroyed exactly once during unwinding.
struct Throws
{
    Guarded guarded;
    Throws() { throw std::runtime_error("boom"); }
};

void CheckArrayNewCase()
{
    constexpr size_t sizes[] = {0, 1, 57, 1000, 70000};
    std::array<unsigned char*, std::size(sizes)> blocks{};
    size_t next = 0;
    for (const size_t n : sizes)
    {
        unsigned char* ptr = new unsigned char[n];
        ICHECK(ptr != nullptr, "new unsigned char[] returned nullptr");
        TrackNewBlock<unsigned char>(ptr, n);
        blocks[next] = ptr;
        next++;
    }
    ICHECK(itest::Blocks().Count() == std::size(sizes), "the ledger does not hold every new[] block");
    itest::Blocks().CheckAll();
    for (unsigned char* ptr : blocks)
    {
        itest::Blocks().Forget(ptr);
        delete[] ptr;
    }
    itest::Blocks().CheckAll();
}

void CheckSingleAndArrayNewCase()
{
    Bytes57* single = new Bytes57;
    ICHECK(single != nullptr, "new Bytes57 returned nullptr");
    TrackNewBlock<Bytes57>(single, sizeof(Bytes57));
    itest::Blocks().CheckAll();

    Bytes57* elements = new Bytes57[7];
    ICHECK(elements != nullptr, "new Bytes57[7] returned nullptr");
    TrackNewBlock<Bytes57>(elements, 7 * sizeof(Bytes57));
    itest::Blocks().CheckAll();

    itest::Blocks().Forget(single);
    delete single;
    itest::Blocks().Forget(elements);
    delete[] elements;
    itest::Blocks().CheckAll();
}

void CheckGuardedArrayNewCase()
{
    Guarded::ResetCounters();
    Guarded* elements = new Guarded[25];
    ICHECK(Guarded::Constructed() == 25, "new Guarded[25] did not construct 25 objects");
    itest::Blocks().CheckAll();
    delete[] elements;
    const bool countsMatch = Guarded::Constructed() == 25 && Guarded::Destroyed() == 25;
    ICHECK(countsMatch, "new Guarded[25] and delete[] did not construct and destroy 25 objects");
    itest::Blocks().CheckAll();
}

void CheckThrowingNewCase()
{
    Guarded::ResetCounters();
    bool caught = false;
    try
    {
        void* block = new Throws;
        static_cast<void>(block);
        ICHECK(false, "new Throws returned instead of throwing std::runtime_error");
    }
    catch (const std::runtime_error& error)
    {
        caught = std::strcmp(error.what(), "boom") == 0;
    }
    const bool unwound = caught && Guarded::Destroyed() == 1;
    ICHECK(unwound, "the throw from a constructor did not destroy the constructed member exactly once");
    itest::Blocks().CheckAll();
}

void CheckAlignedNewCase()
{
    A64* single = new A64;
    ICHECK(reinterpret_cast<uintptr_t>(single) % alignof(A64) == 0, "new A64 returned a block that is not 64-aligned");
    TrackNewBlock<A64>(single, sizeof(A64));
    itest::Blocks().CheckAll();

    A64* elements = new A64[5];
    ICHECK(reinterpret_cast<uintptr_t>(elements) % alignof(A64) == 0,
           "new A64[5] returned a block that is not 64-aligned");
    TrackNewBlock<A64>(elements, 5 * sizeof(A64));
    itest::Blocks().CheckAll();

    std::vector<A4096> overAligned(9);
    ICHECK(reinterpret_cast<uintptr_t>(overAligned.data()) % alignof(A4096) == 0,
           "std::vector<A4096> returned a block that is not 4096-aligned");
    TrackNewBlock<A4096>(overAligned.data(), 9 * sizeof(A4096));
    itest::Blocks().CheckAll();

    itest::Blocks().Forget(single);
    delete single;
    itest::Blocks().Forget(elements);
    delete[] elements;
    itest::Blocks().Forget(overAligned.data());
    itest::Blocks().CheckAll();
}

// The oversized requests are issued through volatile pointers to the
// operators themselves: at -O3 -flto clang folds a huge new-expression whose
// result is only checked afterwards (libstdc++ declares the operators
// __alloc_size__/__malloc__, so the optimizer assumes a fresh non-null
// allocation and deletes the call), while an indirect call always happens.
void CheckNothrowHugeNewCase()
{
    const auto nothrowArray = static_cast<void* (*)(size_t, const std::nothrow_t&) noexcept>(&::operator new[]);
    void* (*volatile nothrowArrayFn)(size_t, const std::nothrow_t&) noexcept = nothrowArray;
    void* chars = nothrowArrayFn(itest::Huge(), std::nothrow);
    ICHECK(chars == nullptr, "new (std::nothrow) char[Huge()] did not return nullptr");

    const auto nothrowAligned =
        static_cast<void* (*)(size_t, std::align_val_t, const std::nothrow_t&) noexcept>(&::operator new[]);
    void* (*volatile nothrowAlignedFn)(size_t, std::align_val_t, const std::nothrow_t&) noexcept = nothrowAligned;
    void* aligned = nothrowAlignedFn(itest::Huge(), std::align_val_t(alignof(A64)), std::nothrow);
    ICHECK(aligned == nullptr, "new (std::nothrow) A64[Huge()] did not return nullptr");
    itest::Blocks().CheckAll();
}

void CheckBadAllocCase()
{
    const auto throwingArray = static_cast<void* (*)(size_t)>(&::operator new[]);
    void* (*volatile throwingArrayFn)(size_t) = throwingArray;
    bool caught = false;
    try
    {
        void* huge = throwingArrayFn(itest::Huge());
        ICHECK(huge == nullptr, "new char[Huge()] returned instead of throwing std::bad_alloc");
    }
    catch (const std::bad_alloc&)
    {
        caught = true;
    }
    ICHECK(caught, "new char[Huge()] did not throw std::bad_alloc");
    itest::Blocks().CheckAll();
}

void CheckSizedDeleteCase()
{
    Bytes57* ptr = new Bytes57;
    ICHECK(ptr != nullptr, "new Bytes57 returned nullptr");
    TrackNewBlock<Bytes57>(ptr, sizeof(Bytes57));
    itest::Blocks().CheckAll();
    // the sized form must release the same block the plain delete would
    itest::Blocks().Forget(ptr);
    ::operator delete(ptr, sizeof(Bytes57));
    itest::Blocks().CheckAll();
}

// A tracked scalar block for a scalar delete form: allocated the way `new T`
// allocates, so the form releases a block of its own family.
void* NewTrackedScalar(size_t size)
{
    void* ptr = ::operator new(size);
    ICHECK(ptr != nullptr, "operator new returned nullptr");
    itest::Blocks().Track(ptr, size);
    return ptr;
}

// The nine forms no new-expression reaches, each called directly through a
// volatile pointer to its own overload: at -O3 -flto the optimizer deletes an
// allocation call it can prove pointless, but an indirect call always happens,
// and the binary keeps its reference to the form - the profiler's form under
// the profiler. The two scalar nothrow new forms return null for an
// impossible size, the seven delete forms each release a live block of their
// family (Forget has re-read the block right before the call: its pattern,
// and whatever the suite's per-block check looks for), and the two throwing
// scalar forms throw std::bad_alloc.
void CheckDirectFormsCase()
{
    // two blocks that live across every call below, so each CheckAll after a
    // form ran re-reads a block the form left alone
    Bytes57* neighbour = new Bytes57[3];
    ICHECK(neighbour != nullptr, "new Bytes57[3] returned nullptr");
    TrackNewBlock<Bytes57>(neighbour, 3 * sizeof(Bytes57));
    A4096* alignedNeighbour = new A4096;
    ICHECK(alignedNeighbour != nullptr, "new A4096 returned nullptr");
    TrackNewBlock<A4096>(alignedNeighbour, sizeof(A4096));
    itest::Blocks().CheckAll();

    // the nothrow scalar new forms: an impossible size gives null, no exception
    {
        void* (*volatile scalarNothrow)(size_t, const std::nothrow_t&) noexcept = &::operator new;
        void* block = scalarNothrow(itest::Huge(), std::nothrow);
        ICHECK(block == nullptr, "operator new(size, nothrow) with an impossible size did not return nullptr");
    }
    {
        void* (*volatile alignedNothrow)(size_t, std::align_val_t, const std::nothrow_t&) noexcept = &::operator new;
        void* block = alignedNothrow(itest::Huge(), std::align_val_t(alignof(A64)), std::nothrow);
        ICHECK(block == nullptr,
               "operator new(size, align_val_t, nothrow) with an impossible size did not return nullptr");
    }
    itest::Blocks().CheckAll();

    // the throwing scalar forms: both throw std::bad_alloc for an impossible size
    {
        void* (*volatile scalarThrowing)(size_t) = &::operator new;
        bool caught = false;
        try
        {
            void* block = scalarThrowing(itest::Huge());
            static_cast<void>(block);
        }
        catch (const std::bad_alloc&)
        {
            caught = true;
        }
        ICHECK(caught, "operator new(size) with an impossible size did not throw std::bad_alloc");
    }
    {
        void* (*volatile alignedThrowing)(size_t, std::align_val_t) = &::operator new;
        bool caught = false;
        try
        {
            void* block = alignedThrowing(itest::Huge(), std::align_val_t(alignof(A64)));
            static_cast<void>(block);
        }
        catch (const std::bad_alloc&)
        {
            caught = true;
        }
        ICHECK(caught, "operator new(size, align_val_t) with an impossible size did not throw std::bad_alloc");
    }
    itest::Blocks().CheckAll();

    // the seven delete forms
    {
        void (*volatile plain)(void*) noexcept = &::operator delete;
        void* block = NewTrackedScalar(57);
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        plain(block);
    }
    itest::Blocks().CheckAll();
    {
        void (*volatile nothrowDelete)(void*, const std::nothrow_t&) noexcept = &::operator delete;
        void* block = NewTrackedScalar(120);
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        nothrowDelete(block, std::nothrow);
    }
    itest::Blocks().CheckAll();
    {
        void (*volatile alignedDelete)(void*, std::align_val_t) noexcept = &::operator delete;
        A64* block = new A64;
        ICHECK(block != nullptr, "new A64 returned nullptr");
        TrackNewBlock<A64>(block, sizeof(A64));
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        alignedDelete(block, std::align_val_t(alignof(A64)));
    }
    itest::Blocks().CheckAll();
    {
        void (*volatile alignedNothrowDelete)(void*, std::align_val_t, const std::nothrow_t&) noexcept =
            &::operator delete;
        A64* block = new A64;
        ICHECK(block != nullptr, "new A64 returned nullptr");
        TrackNewBlock<A64>(block, sizeof(A64));
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        alignedNothrowDelete(block, std::align_val_t(alignof(A64)), std::nothrow);
    }
    itest::Blocks().CheckAll();
    {
        void (*volatile arrayNothrowDelete)(void*, const std::nothrow_t&) noexcept = &::operator delete[];
        constexpr size_t count = 91;
        unsigned char* block = new unsigned char[count];
        ICHECK(block != nullptr, "new unsigned char[91] returned nullptr");
        TrackNewBlock<unsigned char>(block, count);
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        arrayNothrowDelete(block, std::nothrow);
    }
    itest::Blocks().CheckAll();
    {
        void (*volatile arrayAlignedNothrowDelete)(void*, std::align_val_t, const std::nothrow_t&) noexcept =
            &::operator delete[];
        constexpr size_t count = 3;
        A64* block = new A64[count];
        ICHECK(block != nullptr, "new A64[3] returned nullptr");
        TrackNewBlock<A64>(block, count * sizeof(A64));
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        arrayAlignedNothrowDelete(block, std::align_val_t(alignof(A64)), std::nothrow);
    }
    itest::Blocks().CheckAll();
    {
        void (*volatile arraySizedAlignedDelete)(void*, size_t, std::align_val_t) noexcept = &::operator delete[];
        constexpr size_t count = 3;
        A64* block = new A64[count];
        ICHECK(block != nullptr, "new A64[3] returned nullptr");
        TrackNewBlock<A64>(block, count * sizeof(A64));
        itest::Blocks().CheckAll();
        itest::Blocks().Forget(block);
        arraySizedAlignedDelete(block, count * sizeof(A64), std::align_val_t(alignof(A64)));
    }
    itest::Blocks().CheckAll();

    // the neighbours came through every form
    itest::Blocks().Forget(neighbour);
    delete[] neighbour;
    itest::Blocks().Forget(alignedNeighbour);
    delete alignedNeighbour;
    itest::Blocks().CheckAll();
}

void CheckStdContainersCase()
{
    std::string text;
    for (size_t i = 0; i < 4096; i++)
    {
        text.push_back(static_cast<char>('a' + static_cast<int>(i % 26)));
    }
    ICHECK(text.size() == 4096, "the std::string did not grow to 4096 chars");
    bool textOk = true;
    for (size_t i = 0; i < text.size(); i++)
    {
        if (text[i] != static_cast<char>('a' + static_cast<int>(i % 26)))
        {
            textOk = false;
        }
    }
    ICHECK(textOk, "the std::string did not keep the appended chars");
    itest::Blocks().CheckAll();

    std::vector<int> numbers;
    for (size_t i = 0; i < 10000; i++)
    {
        // the growth is the point: every reallocation goes through the allocator
        numbers.push_back(static_cast<int>(i)); // NOLINT(performance-inefficient-vector-operation)
    }
    ICHECK(numbers.size() == 10000, "the std::vector did not grow to 10000 ints");
    numbers.shrink_to_fit();
    ICHECK(numbers.size() == 10000, "shrink_to_fit lost the pushed ints");
    bool numbersOk = true;
    for (size_t i = 0; i < numbers.size(); i++)
    {
        const int expected = static_cast<int>(i);
        if (numbers[i] != expected)
        {
            numbersOk = false;
        }
    }
    ICHECK(numbersOk, "the std::vector did not keep the pushed ints");
    itest::Blocks().CheckAll();
}

void CheckStdFunctionAndExceptionsCase()
{
    std::array<unsigned char, 64> payload{};
    for (size_t i = 0; i < payload.size(); i++)
    {
        payload[i] = static_cast<unsigned char>(i * 3U + 1U);
    }
    bool executed = false;
    const std::function<void()> fn = [payload, &executed]() {
        for (size_t i = 0; i < payload.size(); i++)
        {
            if (payload[i] != static_cast<unsigned char>(i * 3U + 1U))
            {
                return;
            }
        }
        executed = true;
    };
    fn();
    ICHECK(executed, "the std::function did not run with its 64-byte capture intact");
    itest::Blocks().CheckAll();

    Guarded::ResetCounters();
    std::shared_ptr<Guarded> shared = std::make_shared<Guarded>();
    ICHECK(Guarded::Constructed() == 1, "std::make_shared did not construct the Guarded object");
    itest::Blocks().CheckAll();
    shared.reset();
    const bool countsMatch = Guarded::Constructed() == 1 && Guarded::Destroyed() == 1;
    ICHECK(countsMatch, "std::make_shared did not construct and destroy exactly one Guarded object");
    itest::Blocks().CheckAll();

    bool caught = false;
    try
    {
        throw std::runtime_error("std runtime error payload");
    }
    catch (const std::runtime_error& error)
    {
        caught = std::strcmp(error.what(), "std runtime error payload") == 0;
    }
    ICHECK(caught, "the caught std::runtime_error lost its message");
    itest::Blocks().CheckAll();
}

void CheckStdThreadCase()
{
    const std::string greeting = "memhawk thread payload";
    bool threadSawIt = false;
    // by value on purpose: the copy of the string is allocated in the fresh
    // thread, and std::thread copies the argument again for its own state
    std::thread worker(
        [&threadSawIt, &greeting](std::string copy) { // NOLINT(performance-unnecessary-value-param)
            threadSawIt = copy == greeting;
        },
        greeting);
    worker.join();
    ICHECK(threadSawIt, "the joined thread did not receive the string argument");
    itest::Blocks().CheckAll();
}

unsigned int g_newHandlerCalls = 0;

void CountAllocationFailure()
{
    ++g_newHandlerCalls;
    throw std::bad_alloc{};
}

template <typename Allocate>
void CheckNewHandler(const char* form, Allocate allocate, bool shouldThrow)
{
    g_newHandlerCalls = 0;
    const auto previous = std::set_new_handler(CountAllocationFailure);
    bool returnedNull = false;
    bool threw = false;
    try
    {
        returnedNull = allocate() == nullptr;
    }
    catch (const std::bad_alloc&)
    {
        threw = true;
    }
    std::set_new_handler(previous);

    if (g_newHandlerCalls != 1)
    {
        itest::FailFormatted(__FILE__, __LINE__, "%s called new_handler %u times, expected one", form,
                             g_newHandlerCalls);
    }
    if (threw != shouldThrow || returnedNull == shouldThrow)
    {
        itest::FailFormatted(__FILE__, __LINE__, "%s must %s on allocation failure", form,
                             shouldThrow ? "throw bad_alloc" : "return null");
    }
}

} // namespace

int RunCppNewDelete()
{
    CheckArrayNewCase();
    CheckSingleAndArrayNewCase();
    CheckGuardedArrayNewCase();
    CheckThrowingNewCase();
    CheckAlignedNewCase();
    CheckNothrowHugeNewCase();
    CheckBadAllocCase();
    CheckSizedDeleteCase();
    CheckDirectFormsCase();
    CheckStdContainersCase();
    CheckStdFunctionAndExceptionsCase();
    CheckStdThreadCase();

    ICHECK(itest::Blocks().Count() == 0, "the ledger is not empty at the end");
    return EXIT_SUCCESS;
}

int RunCppNewHandler()
{
    constexpr auto alignment = std::align_val_t{alignof(A64)};
    const auto size = itest::Huge();
    void* (*volatile scalar)(size_t) = &::operator new;
    void* (*volatile array)(size_t) = &::operator new[];
    void* (*volatile aligned)(size_t, std::align_val_t) = &::operator new;
    void* (*volatile alignedArray)(size_t, std::align_val_t) = &::operator new[];
    void* (*volatile scalarNothrow)(size_t, const std::nothrow_t&) noexcept = &::operator new;
    void* (*volatile arrayNothrow)(size_t, const std::nothrow_t&) noexcept = &::operator new[];
    void* (*volatile alignedNothrow)(size_t, std::align_val_t, const std::nothrow_t&) noexcept = &::operator new;
    void* (*volatile alignedArrayNothrow)(size_t, std::align_val_t, const std::nothrow_t&) noexcept = &::operator new[];

    CheckNewHandler("operator new", [&] { return scalar(size); }, true);
    CheckNewHandler("operator new[]", [&] { return array(size); }, true);
    CheckNewHandler("aligned operator new", [&] { return aligned(size, alignment); }, true);
    CheckNewHandler("aligned operator new[]", [&] { return alignedArray(size, alignment); }, true);
    CheckNewHandler("nothrow operator new", [&] { return scalarNothrow(size, std::nothrow); }, false);
    CheckNewHandler("nothrow operator new[]", [&] { return arrayNothrow(size, std::nothrow); }, false);
    CheckNewHandler("aligned nothrow operator new", [&] { return alignedNothrow(size, alignment, std::nothrow); }, false);
    CheckNewHandler("aligned nothrow operator new[]", [&] { return alignedArrayNothrow(size, alignment, std::nothrow); },
                    false);
    return EXIT_SUCCESS;
}

} // namespace itest::workload
