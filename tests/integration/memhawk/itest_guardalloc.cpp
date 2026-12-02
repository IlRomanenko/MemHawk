// Guard allocator for the LD_PRELOAD integration tests.
//
// Loaded as LD_PRELOAD=libmemhawk.so:itest_guardalloc.so, right after the
// profiler. The profiler resolves its raw allocator through dlsym(RTLD_NEXT),
// which lands here, so every raw block of the profiler lives in a mapping of
// its own:
//
//   [slack][guard header 16B][user area][PROT_NONE guard page]
//
// The user area is the requested size rounded up to the block's alignment,
// and it ends exactly where the guard page begins, so a write past the
// rounded area faults within a few bytes. The rounding itself — up to
// alignment - 1 bytes between the requested size and the guard page —
// belongs to nobody: it is filled with a poison byte when the block is
// created and verified when the block is freed or reallocated, so an overrun
// that stops inside those bytes is caught too. free() unmaps the mapping, so
// a use-after-free faults. free() of a pointer that never came from here, or
// of an already freed one, aborts with a message, and so does a smashed
// block header or an overwritten slack. A mistake of the profiler on a raw
// block therefore fails at the exact spot instead of silently corrupting the
// heap underneath.
//
// The library must not call malloc/calloc/realloc/free/dlsym itself, directly
// or through the C++ runtime, and must not have static initializers that
// allocate: the only memory calls used inside are mmap, munmap and mprotect
// (getpagesize() is a pure query), and diagnostics go to stderr through
// write(), each followed by abort(). Every failure message starts with
// "itest_guardalloc: ".

#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <unistd.h>

// The global project flags compile everything with -fvisibility=hidden; these
// definitions must stay visible for LD_PRELOAD, and 'used' keeps them alive
// under LTO.
#define GUARD_EXPORT __attribute__((visibility("default"), used))

namespace
{

// The guard header is private bookkeeping directly before the user area (the
// raw pointer the profiler receives). kMinAlignment is what the malloc family
// must return (alignof(max_align_t)); the profiler needs it to place its own
// 16-byte header in front of the user block.
constexpr size_t kHeaderSize = 16;
constexpr size_t kMinAlignment = 16;

// Arbitrary 64-bit marker of a live block; unrelated to the profiler's own
// on-block header.
constexpr uint64_t kMagic = 0x173A1D0CA11B100DULL;

// The fill of the slack: the bytes between a block's requested size and the
// guard page. Nobody writes there legitimately — the profiler puts its header
// at the start of the raw block and the client's data right after it, both
// inside the requested size — so any other byte is an overrun.
constexpr uint8_t kSlackByte = 0xB7;

struct BlockHeader
{
    uint64_t magic = 0;
    uint64_t size = 0;
};

static_assert(sizeof(BlockHeader) == kHeaderSize, "the guard header must be 16 bytes");

// Fixed open-addressing table of live blocks: pointer -> mapping base, mapping
// length, the requested size (to verify the block header) and the rounded
// size (to verify the slack). The capacity is a power of two well above what
// the contract workload plus the profiler's own bookkeeping keep alive at
// once; the storage itself comes from mmap and is never freed.
constexpr size_t kTableCapacity = size_t{1} << 16;
static_assert((kTableCapacity & (kTableCapacity - 1)) == 0, "the table capacity must be a power of two");

struct Slot
{
    const void* key = nullptr;
    void* base = nullptr;
    size_t total = 0;
    size_t size = 0;
    size_t served = 0; // the requested size rounded up to the alignment
};

constexpr size_t kTableBytes = kTableCapacity * sizeof(Slot);
constexpr size_t kNotFound = static_cast<size_t>(-1);

// Process-wide state. Constant-initialized: the table is mapped lazily on the
// first allocation, under the lock, and no static initializer allocates.
Slot* g_slots = nullptr;
size_t g_usedSlots = 0;
std::atomic_flag g_tableLock;

class TableLock
{
public:
    TableLock()
    {
        while (g_tableLock.test_and_set(std::memory_order_acquire))
        {
            // spin
        }
    }

    ~TableLock()
    {
        g_tableLock.clear(std::memory_order_release);
    }

    TableLock(const TableLock&) = delete;
    TableLock& operator=(const TableLock&) = delete;
};

// Writes exactly the bytes of the text: a view need not be terminated, and no
// terminator belongs on stderr.
void WriteAll(std::string_view text)
{
    while (!text.empty())
    {
        const ssize_t written = write(STDERR_FILENO, text.data(), text.size());
        if (written <= 0)
        {
            return;
        }
        text.remove_prefix(static_cast<size_t>(written));
    }
}

void WriteHex(uint64_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    char buffer[sizeof(value) * 2] = {};
    for (size_t i = 0; i < sizeof(buffer); i++)
    {
        buffer[sizeof(buffer) - 1 - i] = kDigits[(value >> (i * 4U)) & 0xFU];
    }
    WriteAll(std::string_view(buffer, sizeof(buffer)));
}

void WriteHexByte(uint8_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    const char digits[sizeof(value) * 2] = {kDigits[(value >> 4U) & 0xFU], kDigits[value & 0xFU]};
    WriteAll(std::string_view(digits, sizeof(digits)));
}

void WriteDec(uint64_t value)
{
    char buffer[20] = {};
    size_t length = 0;
    do
    {
        buffer[length] = static_cast<char>('0' + static_cast<int>(value % 10));
        length++;
        value /= 10;
    } while (value != 0);
    for (size_t i = 0; i < length / 2; i++)
    {
        const char digit = buffer[i];
        buffer[i] = buffer[length - 1 - i];
        buffer[length - 1 - i] = digit;
    }
    WriteAll(std::string_view(buffer, length));
}

// abort() without <cstdlib>: that header declares malloc with __THROW, which
// would clash with the allocator definitions below.
[[noreturn]] void Abort()
{
    __builtin_abort();
}

void WriteErrno(std::string_view what)
{
    WriteAll(what);
    WriteDec(static_cast<uint64_t>(errno));
    WriteAll("\n");
}

[[noreturn]] void Die(std::string_view what, const void* ptr)
{
    WriteAll("itest_guardalloc: ");
    WriteAll(what);
    WriteAll(" 0x");
    WriteHex(reinterpret_cast<uintptr_t>(ptr));
    WriteAll("\n");
    Abort();
}

[[noreturn]] void DieDamagedHeader(const void* ptr, const BlockHeader& found, size_t expectedSize)
{
    WriteAll("itest_guardalloc: the header of the block 0x");
    WriteHex(reinterpret_cast<uintptr_t>(ptr));
    WriteAll(" is damaged: magic 0x");
    WriteHex(found.magic);
    WriteAll(", size ");
    WriteDec(found.size);
    WriteAll(", expected ");
    WriteDec(expectedSize);
    WriteAll("\n");
    Abort();
}

size_t HashOf(const void* key)
{
    uint64_t value = reinterpret_cast<uintptr_t>(key);
    value ^= value >> 30;
    value *= 0xBF58476D1CE4E5B9ULL;
    value ^= value >> 27;
    value *= 0x94D049BB133111EBULL;
    value ^= value >> 31;
    return static_cast<size_t>(value);
}

bool IsPowerOfTwo(size_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

size_t PageSize()
{
    const int value = getpagesize();
    return value > 0 ? static_cast<size_t>(value) : 4096U;
}

// All table functions below must be called with the lock held.
void EnsureTable()
{
    if (g_slots != nullptr)
    {
        return;
    }
    void* const storage = mmap(nullptr, kTableBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (storage == MAP_FAILED)
    {
        WriteErrno("itest_guardalloc: mmap of the pointer table failed: errno ");
        Abort();
    }
    g_slots = static_cast<Slot*>(storage);
}

size_t FindSlot(const void* key)
{
    size_t index = HashOf(key) & (kTableCapacity - 1);
    for (;;)
    {
        const Slot& slot = g_slots[index];
        if (slot.key == nullptr)
        {
            return kNotFound;
        }
        if (slot.key == key)
        {
            return index;
        }
        index = (index + 1) & (kTableCapacity - 1);
    }
}

void InsertSlot(const void* key, void* base, size_t total, size_t size, size_t served)
{
    // one slot must always stay empty to terminate the probe sequences
    if (g_usedSlots + 1 >= kTableCapacity)
    {
        WriteAll("itest_guardalloc: the pointer table is full: ");
        WriteDec(g_usedSlots);
        WriteAll(" live blocks, capacity ");
        WriteDec(kTableCapacity);
        WriteAll("\n");
        Abort();
    }
    size_t index = HashOf(key) & (kTableCapacity - 1);
    while (g_slots[index].key != nullptr)
    {
        index = (index + 1) & (kTableCapacity - 1);
    }
    Slot& slot = g_slots[index];
    slot.key = key;
    slot.base = base;
    slot.total = total;
    slot.size = size;
    slot.served = served;
    g_usedSlots++;
}

void EraseSlot(size_t hole)
{
    // Backward-shift deletion: the following cluster is rehashed, so no
    // tombstones are ever needed and the probe sequences stay valid.
    g_usedSlots--;
    for (;;)
    {
        size_t index = hole;
        for (;;)
        {
            index = (index + 1) & (kTableCapacity - 1);
            if (g_slots[index].key == nullptr)
            {
                g_slots[hole].key = nullptr;
                return;
            }
            const size_t home = HashOf(g_slots[index].key) & (kTableCapacity - 1);
            // the entry may stay in place when its home lies cyclically
            // inside (hole, index]
            const bool stays = (index > hole) ? (home > hole && home <= index) : (home > hole || home <= index);
            if (!stays)
            {
                break;
            }
        }
        g_slots[hole] = g_slots[index];
        hole = index;
    }
}

// The header round-trips through bytes: they sit before the beginning of the
// block, plain pointer arithmetic there is UB, and the support header of the
// test binaries reads the profiler's header the same way.
using HeaderBytes = std::array<uint8_t, kHeaderSize>;

void WriteHeader(void* userPtr, size_t size)
{
    const HeaderBytes bytes = std::bit_cast<HeaderBytes>(BlockHeader{kMagic, static_cast<uint64_t>(size)});
    void* const headerPtr = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(userPtr) - kHeaderSize);
    std::memcpy(headerPtr, bytes.data(), kHeaderSize);
}

BlockHeader ReadHeader(const void* userPtr)
{
    const void* const headerPtr = reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(userPtr) - kHeaderSize);
    HeaderBytes bytes{};
    std::memcpy(bytes.data(), headerPtr, kHeaderSize);
    return std::bit_cast<BlockHeader>(bytes);
}

// Poisons the slack [userPtr + size, userPtr + served), the rounding of the
// block up to its alignment. It ends where the guard page begins, so it is
// always inside the read-write pages.
void FillSlack(uint8_t* userPtr, size_t size, size_t served)
{
    for (size_t i = size; i < served; i++)
    {
        userPtr[i] = kSlackByte;
    }
}

// The counterpart, for a live block: a byte that is not the poison was
// written past the requested size of the block.
void VerifySlack(const void* ptr, size_t size, size_t served)
{
    const auto* bytes = static_cast<const uint8_t*>(ptr);
    for (size_t i = size; i < served; i++)
    {
        if (bytes[i] != kSlackByte)
        {
            WriteAll("itest_guardalloc: slack of 0x");
            WriteHex(reinterpret_cast<uintptr_t>(ptr));
            WriteAll(" was overwritten: the byte at +");
            WriteDec(i - size);
            WriteAll(" past the requested size holds 0x");
            WriteHexByte(bytes[i]);
            WriteAll(" (block of ");
            WriteDec(size);
            WriteAll(" bytes, rounded to ");
            WriteDec(served);
            WriteAll(")\n");
            Abort();
        }
    }
}

// One anonymous mapping per block. The user area is rounded up to the
// alignment and ends exactly where the guard page begins, so the header plus
// the rounded area fit into the read-write pages and the block can serve any
// alignment.
void* Allocate(size_t size, size_t alignment)
{
    if (!IsPowerOfTwo(alignment))
    {
        errno = EINVAL;
        return nullptr;
    }
    const size_t pageSize = PageSize();
    if (alignment < kMinAlignment)
    {
        alignment = kMinAlignment;
    }

    if (size > SIZE_MAX - (alignment - 1) || size + (alignment - 1) > SIZE_MAX - kHeaderSize)
    {
        // the rounded size overflows
        errno = ENOMEM;
        return nullptr;
    }
    const size_t servedSize = (size + (alignment - 1)) & ~(alignment - 1);
    const size_t needed = kHeaderSize + servedSize;

    // The read-write region ends on a boundary that is a multiple of the page
    // size and of the alignment, so the user pointer can be aligned while the
    // area still ends exactly at the guard page. unit is a multiple of both.
    const size_t unit = alignment > pageSize ? alignment : pageSize;
    if (needed > SIZE_MAX - (unit - 1))
    {
        errno = ENOMEM;
        return nullptr;
    }
    const size_t rwBytes = (needed + (unit - 1)) & ~(unit - 1);
    if (rwBytes > SIZE_MAX - pageSize)
    {
        errno = ENOMEM;
        return nullptr;
    }
    const size_t total = rwBytes + pageSize;
    // Extra space in the reservation, so that the mapping base can be aligned
    // by trimming; unit is page-aligned, which keeps both trims whole-page.
    if (total > SIZE_MAX - unit)
    {
        errno = ENOMEM;
        return nullptr;
    }
    const size_t reserve = total + unit;

    void* const reserved = mmap(nullptr, reserve, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (reserved == MAP_FAILED)
    {
        errno = ENOMEM;
        return nullptr;
    }

    const uintptr_t reservedStart = reinterpret_cast<uintptr_t>(reserved);
    const uintptr_t base = (reservedStart + (unit - 1)) & ~(static_cast<uintptr_t>(unit) - 1);
    if (base != reservedStart)
    {
        munmap(reserved, base - reservedStart);
    }
    // both trims stay inside the reservation: the kernel hands out disjoint
    // ranges, and anything past reservedStart + reserve belongs to a neighbour
    const uintptr_t reservedEnd = reservedStart + reserve;
    const uintptr_t mappingEnd = base + total;
    if (reservedEnd != mappingEnd)
    {
        munmap(reinterpret_cast<void*>(mappingEnd), reservedEnd - mappingEnd);
    }
    if (mprotect(reinterpret_cast<void*>(base + rwBytes), pageSize, PROT_NONE) != 0)
    {
        // The layout arithmetic above is wrong if this can happen; no
        // half-built block may stay behind.
        munmap(reinterpret_cast<void*>(base), total);
        WriteErrno("itest_guardalloc: mprotect of the guard page failed: errno ");
        Abort();
    }

    void* const userPtr = reinterpret_cast<void*>(base + rwBytes - servedSize);
    WriteHeader(userPtr, size);
    FillSlack(static_cast<uint8_t*>(userPtr), size, servedSize);

    {
        const TableLock lock;
        EnsureTable();
        InsertSlot(userPtr, reinterpret_cast<void*>(base), total, size, servedSize);
    }
    return userPtr;
}

void Deallocate(void* ptr)
{
    const TableLock lock;
    EnsureTable();
    const size_t index = FindSlot(ptr);
    if (index == kNotFound)
    {
        Die("free of a pointer that was not allocated here", ptr);
    }
    const Slot slot = g_slots[index];
    const BlockHeader header = ReadHeader(ptr);
    if (header.magic != kMagic || header.size != slot.size)
    {
        DieDamagedHeader(ptr, header, slot.size);
    }
    VerifySlack(ptr, slot.size, slot.served);
    EraseSlot(index);
    munmap(slot.base, slot.total);
}

void* Reallocate(void* ptr, size_t size)
{
    if (ptr == nullptr)
    {
        return Allocate(size, kMinAlignment);
    }
    if (size == 0)
    {
        // match glibc: a zero size releases the block
        Deallocate(ptr);
        return nullptr;
    }

    Slot old;
    {
        const TableLock lock;
        EnsureTable();
        const size_t index = FindSlot(ptr);
        if (index == kNotFound)
        {
            Die("realloc of a pointer that was not allocated here", ptr);
        }
        const BlockHeader header = ReadHeader(ptr);
        if (header.magic != kMagic || header.size != g_slots[index].size)
        {
            DieDamagedHeader(ptr, header, g_slots[index].size);
        }
        // the old block is about to go: its rounding must still be the poison
        VerifySlack(ptr, g_slots[index].size, g_slots[index].served);
        old = g_slots[index];
    }

    // allocate first: a failed realloc keeps the old block intact. The fresh
    // block comes poisoned from Allocate, and the copy below moves at most the
    // old requested size, so its slack stays intact.
    void* const fresh = Allocate(size, kMinAlignment);
    if (fresh == nullptr)
    {
        return nullptr;
    }
    std::memcpy(fresh, ptr, std::min(old.size, size));

    {
        const TableLock lock;
        const size_t index = FindSlot(ptr);
        // the caller owns the block, so no other thread can have removed it
        if (index == kNotFound)
        {
            Die("realloc lost the old block from the table", ptr);
        }
        EraseSlot(index);
    }
    munmap(old.base, old.total);
    return fresh;
}

void* Callocate(size_t count, size_t elementSize)
{
    if (elementSize != 0 && count > SIZE_MAX / elementSize)
    {
        errno = ENOMEM;
        return nullptr;
    }
    // anonymous mappings are zero-filled
    return Allocate(count * elementSize, kMinAlignment);
}

} // namespace

extern "C" {

GUARD_EXPORT void* malloc(size_t size)
{
    return Allocate(size, kMinAlignment);
}

GUARD_EXPORT void* calloc(size_t count, size_t elementSize)
{
    return Callocate(count, elementSize);
}

GUARD_EXPORT void* realloc(void* ptr, size_t size)
{
    return Reallocate(ptr, size);
}

GUARD_EXPORT void free(void* ptr)
{
    if (ptr != nullptr)
    {
        Deallocate(ptr);
    }
}

GUARD_EXPORT void* aligned_alloc(size_t alignment, size_t size)
{
    return Allocate(size, alignment);
}

GUARD_EXPORT void* memalign(size_t alignment, size_t size)
{
    return Allocate(size, alignment);
}

GUARD_EXPORT int posix_memalign(void** memptr, size_t alignment, size_t size)
{
    if (!IsPowerOfTwo(alignment) || alignment % sizeof(void*) != 0)
    {
        return EINVAL;
    }
    void* ptr = Allocate(size, alignment);
    if (ptr == nullptr)
    {
        return ENOMEM;
    }
    *memptr = ptr;
    return 0;
}

GUARD_EXPORT void* valloc(size_t size)
{
    return Allocate(size, PageSize());
}

GUARD_EXPORT void* pvalloc(size_t size)
{
    const size_t pageSize = PageSize();
    // pvalloc never serves an empty area: a zero request still gets one page
    size_t roundedSize = size == 0 ? 1 : size;
    if (roundedSize > SIZE_MAX - (pageSize - 1))
    {
        errno = ENOMEM;
        return nullptr;
    }
    roundedSize = (roundedSize + (pageSize - 1)) & ~(pageSize - 1);
    return Allocate(roundedSize, pageSize);
}

} // extern "C"
