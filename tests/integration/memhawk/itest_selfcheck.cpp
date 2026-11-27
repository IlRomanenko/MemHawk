#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "itest_support.h"
#include "../contract/workloads/selfcheck.h"

namespace
{

// The allocator entry points, read through volatile: the optimizer must not
// fold them. At -O3 -flto LLVM proves a direct malloc(40) plus an
// out-of-bounds memset to be undefined behaviour and deletes the stores
// together with the whole malloc/free pair; the controls must actually
// commit their mistakes at run time.
auto* volatile mallocFn = &malloc;
auto* volatile freeFn = &free;

// The guard allocator ends the user area exactly where the guard page begins:
// the second memset must fault before free() runs.
void OverflowMistake()
{
    unsigned char* p = static_cast<unsigned char*>(mallocFn(40));
    ICHECK(p != nullptr, "malloc(40) returned nullptr");
    std::memset(p, 0xAA, 40);
    std::memset(p + 40, 0x55, 64);
    freeFn(p);
}

// The guard allocator unmaps the block on free: the write must fault.
void UseAfterFreeMistake()
{
    unsigned char* p = static_cast<unsigned char*>(mallocFn(40));
    ICHECK(p != nullptr, "malloc(40) returned nullptr");
    freeFn(p);
    static_cast<volatile unsigned char*>(p)[0] = 1;
}

// A glibc chunk that never went through the hooks: the guard allocator must
// reject the free of a pointer it does not know, with its own line on stderr.
void ForeignFreeMistake()
{
    void* raw = itest::OrdinaryMalloc(32);
    ICHECK(raw != nullptr, "OrdinaryMalloc(32) returned nullptr");
    free(raw); // NOLINT(cppcoreguidelines-no-malloc)
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: itest_selfcheck <case>\n");
        return 2;
    }

    itest::Init("itest_selfcheck");
    const char* theCase = argv[1];

    // A guard case must find the guard allocator in the process; every other
    // case takes its mode from the environment like a matrix binary does.
    if (std::strcmp(theCase, "overflow") == 0 || std::strcmp(theCase, "use_after_free") == 0
        || std::strcmp(theCase, "foreign_free") == 0)
    {
        itest::CheckMode(itest::Mode::Guard);
    }
    else
    {
        itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    }

    if (std::strcmp(theCase, "header") == 0)
    {
        void* ptr = malloc(300); // NOLINT(cppcoreguidelines-no-malloc)
        itest::Blocks().Track(ptr, 300);
        // one byte of the header's size field, which the block's pattern never covers
        auto* headerBytes = static_cast<unsigned char*>(ptr) - itest::kHeaderOffset;
        uint64_t size = 0;
        std::memcpy(&size, headerBytes, sizeof(size));
        size += 1;
        std::memcpy(headerBytes, &size, sizeof(size));
        itest::Blocks().Check(ptr); // must report the header and end the process
        return 0;
    }

    // Each guard control commits its mistake in a forked child and passes only
    // on the line the helper prints once it has seen the child die the right
    // way; see JudgeMistake in contract/workloads/selfcheck.h.
    if (std::strcmp(theCase, "overflow") == 0)
    {
        return itest::workload::JudgeMistake(OverflowMistake, SIGSEGV, nullptr, "judge: overflow");
    }
    if (std::strcmp(theCase, "use_after_free") == 0)
    {
        return itest::workload::JudgeMistake(UseAfterFreeMistake, SIGSEGV, nullptr, "judge: use after free");
    }
    if (std::strcmp(theCase, "foreign_free") == 0)
    {
        return itest::workload::JudgeMistake(ForeignFreeMistake, SIGABRT,
                                             "itest_guardalloc: free of a pointer that was not allocated here",
                                             "judge: foreign free");
    }

    return itest::workload::RunSelfcheck(theCase);
}
