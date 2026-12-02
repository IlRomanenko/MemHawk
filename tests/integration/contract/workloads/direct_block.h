#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unistd.h>

namespace itest::workload
{

// Used where the ledger cannot be called, including inside a loader callback
// and on the worker threads of fork_busy.
struct DirectBlock
{
    uint8_t* data = nullptr;
    size_t size = 0;
    uint8_t pattern = 0;

    static DirectBlock Make(size_t size, uint8_t pattern)
    {
        auto* volatile allocate = &std::malloc;
        auto* data = static_cast<uint8_t*>(allocate(size));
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
        const volatile uint8_t* bytes = data;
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

// Writes exactly the bytes of the message: a view need not be terminated, and
// no terminator belongs on stderr.
[[noreturn]] inline void FailInLibrary(std::string_view message)
{
    static_cast<void>(write(STDERR_FILENO, message.data(), message.size()));
    _exit(3);
}

} // namespace itest::workload
