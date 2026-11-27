#pragma once

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace itest::workload
{

// Used where the ledger cannot be called, including inside a loader callback
// and on the worker threads of fork_busy.
struct DirectBlock
{
    unsigned char* data = nullptr;
    size_t size = 0;
    unsigned char pattern = 0;

    static DirectBlock Make(size_t size, unsigned char pattern)
    {
        auto* volatile allocate = &std::malloc;
        auto* data = static_cast<unsigned char*>(allocate(size));
        if (data != nullptr)
        {
            std::memset(data, pattern, size);
        }
        return {data, size, pattern};
    }

    bool Check() const
    {
        if (data == nullptr)
        {
            return false;
        }
        const volatile unsigned char* bytes = data;
        for (size_t i = 0; i < size; ++i)
        {
            if (bytes[i] != pattern)
            {
                return false;
            }
        }
        return true;
    }

    bool Release()
    {
        const bool intact = Check();
        auto* volatile release = &std::free;
        release(data);
        *this = {};
        return intact;
    }
};

template <size_t Size>
[[noreturn]] void FailInLibrary(const char (&message)[Size])
{
    static_cast<void>(write(STDERR_FILENO, message, Size - 1));
    _exit(3);
}

} // namespace itest::workload
