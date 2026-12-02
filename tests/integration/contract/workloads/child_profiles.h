#pragma once

// The profiles that child processes leave behind, for the workloads that give
// their children a directory of their own (fork_cases, fork_busy).
//
// A protobuf profile is a stream of length-prefixed messages: eight bytes of
// big-endian length, then that many bytes of a compressed message. The writer
// (source/memhawk/src/impl/writers/proto_writer.cpp) puts two messages into
// the file when it opens it, the process info and an empty snapshot, and one
// more for each later snapshot. Three complete frames require a snapshot
// after startup. The frame count cannot distinguish periodic and final dumps.
//
// The default file name is memhawk_<program name>_<pid>_protobuf.binpb, in the
// directory that logging.log_dir names (GetProcessLogName in
// source/memhawk/src/impl/logging/log_api.cpp).

#include "itest_support.h"

#include <sys/stat.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace itest::workload::child_profiles
{

constexpr char kSuffix[] = "_protobuf.binpb";
constexpr size_t kPathCapacity = 4096;
constexpr int kStartupFrames = 2;
constexpr int kMinSnapshotFrames = kStartupFrames + 1;
// The most one frame of a profile may hold, as in the profile checker.
constexpr uint64_t kMaxFrameBytes = uint64_t{16} << 20U;

// Joins dir and name into path. Each is a view, so its length travels with it.
inline void JoinPath(std::string_view dir, std::string_view name, char (&path)[kPathCapacity])
{
    const int len = std::snprintf(path, sizeof(path), "%.*s/%.*s", static_cast<int>(dir.size()), dir.data(),
                                  static_cast<int>(name.size()), name.data());
    const bool fits = len > 0 && static_cast<size_t>(len) < sizeof(path);
    ICHECK(fits, "the path of an entry of the children's profile directory did not fit");
}

// The part of path after the last slash: a view into path itself.
inline std::string_view BaseName(std::string_view path)
{
    const size_t slash = path.find_last_of('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// True for the default profile name of a process that runs program:
// memhawk_<program>_<pid>_protobuf.binpb, the pid being at least one digit.
inline bool IsProfileOf(std::string_view name, std::string_view program)
{
    constexpr std::string_view kPrefix = "memhawk_";
    if (!name.starts_with(kPrefix))
    {
        return false;
    }
    const std::string_view afterPrefix = name.substr(kPrefix.size());
    if (!afterPrefix.starts_with(program))
    {
        return false;
    }
    // the underscore, then the digits, then exactly the suffix
    const std::string_view tail = afterPrefix.substr(program.size());
    if (tail.size() < 2 || tail.front() != '_')
    {
        return false;
    }
    const std::string_view afterUnderscore = tail.substr(1);
    const size_t nonDigit = afterUnderscore.find_first_not_of("0123456789");
    const size_t digitCount = nonDigit == std::string_view::npos ? afterUnderscore.size() : nonDigit;
    return digitCount > 0 && afterUnderscore.substr(digitCount) == kSuffix;
}

// Bytes read, at most size; fewer only at the end of the file, -1 on an error.
inline ssize_t ReadUpTo(int fd, uint8_t* data, size_t size)
{
    size_t done = 0;
    while (done < size)
    {
        const ssize_t got = read(fd, data + done, size - done);
        if (got < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return -1;
        }
        if (got == 0)
        {
            break;
        }
        done += static_cast<size_t>(got);
    }
    return static_cast<ssize_t>(done);
}

// The frames of one profile; -1 when the file is not such a stream: a length
// of zero or past the limit, or a frame that runs past the end of the file.
inline int CountFrames(const char* path)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return -1;
    }
    int frames = -1;
    struct stat status{};
    if (fstat(fd, &status) == 0)
    {
        frames = 0;
        for (;;)
        {
            uint8_t header[8] = {};
            const ssize_t got = ReadUpTo(fd, header, sizeof(header));
            if (got == 0)
            {
                break; // the next frame would start at the end of the file: a whole stream
            }
            uint64_t length = 0;
            if (std::cmp_equal(got, sizeof(header)))
            {
                for (const uint8_t byte : header)
                {
                    length = (length << 8) | byte;
                }
            }
            if (length == 0 || length > kMaxFrameBytes)
            {
                frames = -1;
                break;
            }
            const off_t position = lseek(fd, static_cast<off_t>(length), SEEK_CUR);
            if (position == static_cast<off_t>(-1) || position > status.st_size)
            {
                frames = -1;
                break;
            }
            frames++;
        }
    }
    close(fd);
    return frames;
}

// The whole file, read into buffer; the number of bytes. Fails the test when
// the file cannot be read or is larger than the buffer.
template <size_t Capacity>
size_t ReadWhole(const char* path, std::array<uint8_t, Capacity>& buffer)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    ICHECK(fd >= 0, "open of the parent's profile failed");
    const ssize_t got = ReadUpTo(fd, buffer.data(), buffer.size());
    if (got < 0)
    {
        FailFormatted(__FILE__, __LINE__, "read of the parent's profile failed: errno %d", errno);
    }
    const size_t length = static_cast<size_t>(got);
    if (length == buffer.size())
    {
        uint8_t extra = 0;
        const ssize_t more = ReadUpTo(fd, &extra, 1);
        if (more < 0)
        {
            FailFormatted(__FILE__, __LINE__, "read of the parent's profile failed: errno %d", errno);
        }
        ICHECK(more == 0, "the parent's profile is larger than the buffer that holds it");
    }
    close(fd);
    return length;
}

} // namespace itest::workload::child_profiles
