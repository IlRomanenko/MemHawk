// libc functions that allocate and free through the allocator entry points.
//
// Ten tracked neighbour blocks are allocated first and freed last, and the
// ledger re-checks all of them after every libc call below: a libc allocation
// that damages a neighbour is seen as a broken pattern or a broken profiler
// header. Memory a libc function hands back (strdup, getline, getdelim, glob,
// realpath, getcwd, scandir, the open_memstream buffer) is released with the
// matching libc call. The strdup buffer also passes through realloc, then
// enters the ledger once the copied string has been checked. The fopen case's
// setvbuf buffer is allocated here with malloc and freed after fclose because
// stdio fills and uses it itself.

#include "libc_allocators.h"

#include "itest_support.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <clocale>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fnmatch.h>
#include <glob.h>
#include <malloc.h>
#include <regex.h>
#include <string>
#include <unistd.h>

namespace itest::workload
{
namespace
{

// Releases memory a libc function handed back: free(3) is the matching call
// for strdup, strndup, asprintf, getline, getdelim, realpath, getcwd, scandir
// and the open_memstream buffer.
void LibcFree(void* ptr)
{
    free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
}

constexpr size_t kNeighbourSizes[] = {16, 77, 300, 512, 1023, 1111, 4096, 5000, 16384, 65536};

// The neighbour blocks, in allocation order; they live for the whole run.
std::array<void*, std::size(kNeighbourSizes)> g_neighbours{};

void AllocateNeighbours()
{
    for (size_t i = 0; i < std::size(kNeighbourSizes); i++)
    {
        void* ptr = malloc(kNeighbourSizes[i]); // NOLINT(cppcoreguidelines-no-malloc)
        ICHECK(ptr != nullptr, "malloc for a neighbour block returned nullptr");
        itest::Blocks().Track(ptr, kNeighbourSizes[i]);
        g_neighbours[i] = ptr;
    }
    ICHECK(itest::Blocks().Count() == std::size(kNeighbourSizes), "the ledger does not hold every neighbour block");
    itest::Blocks().CheckAll();
}

void FreeNeighbours()
{
    for (void* ptr : g_neighbours)
    {
        itest::Blocks().Forget(ptr);
        free(ptr); // NOLINT(cppcoreguidelines-no-malloc)
    }
    itest::Blocks().CheckAll();
}

constexpr int kChunkCount = 10;
// "chunk-NN-" plus 70 filler bytes, so every chunk is printable, NUL-free and
// distinct from its neighbours.
constexpr int kChunkBytes = 79;
constexpr size_t kChunkLen = static_cast<size_t>(kChunkBytes);

constexpr size_t kGetDelimRecordCount = 100;
constexpr size_t kGetDelimFieldCount = 3;
// a field body carries ((record * kGetDelimFieldCount + field) % 25) * this + 1
// chars, so the longest body is 2401 chars and getdelim must grow its buffer
// far past its first allocation
constexpr size_t kGetDelimFieldStep = 100;
constexpr size_t kGetDelimLongestBody = (25 - 1) * kGetDelimFieldStep + 1;

// Fills chunk with kChunkBytes printable chars and a terminating NUL: a pure
// function of the index.
void BuildChunk(int index, char* chunk)
{
    const int prefixLen = std::snprintf(chunk, kChunkLen + 1, "chunk-%02d-", index);
    ICHECK(prefixLen == 9, "the chunk prefix did not fit");
    for (int i = prefixLen; i < kChunkBytes; i++)
    {
        chunk[i] = static_cast<char>('a' + ((index + i) % 26));
    }
    chunk[kChunkBytes] = '\0';
}

void CheckStrDupCase()
{
    constexpr size_t kOriginalLen = 300;
    char original[kOriginalLen + 1] = {};
    for (size_t i = 0; i < kOriginalLen; i++)
    {
        original[i] = static_cast<char>('a' + static_cast<int>(i % 26));
    }

    char* dup = strdup(original);
    ICHECK(dup != nullptr, "strdup returned nullptr");
    ICHECK(std::strcmp(dup, original) == 0, "strdup did not copy the string");
    itest::Blocks().CheckAll();

    constexpr size_t kGrownSize = sizeof(original) + 317;
    auto* volatile reallocFn = &realloc;
    auto* grown = static_cast<char*>(reallocFn(dup, kGrownSize));
    ICHECK(grown != nullptr, "realloc of a strdup buffer failed");
    ICHECK(std::memcmp(grown, original, sizeof(original)) == 0, "realloc did not preserve the strdup buffer");
    itest::Blocks().Track(grown, kGrownSize);
    itest::Blocks().CheckAll();
    itest::Blocks().Forget(grown);
    LibcFree(grown);
    itest::Blocks().CheckAll();

    char* limited = strndup(original, 100);
    ICHECK(limited != nullptr, "strndup returned nullptr");
    const bool limitedOk = std::strlen(limited) == 100 && std::strncmp(limited, original, 100) == 0;
    ICHECK(limitedOk, "strndup(s, 100) did not copy exactly the first 100 chars");
    itest::Blocks().CheckAll();
    LibcFree(limited);
    itest::Blocks().CheckAll();

    char* printed = nullptr;
    const int printedLen = asprintf(&printed, "%d-%s", 12345, original);
    ICHECK(printedLen > 0, "asprintf did not report the written length");
    ICHECK(printed != nullptr, "asprintf left the buffer null");
    constexpr int kPrintedLen = 6 + static_cast<int>(kOriginalLen); // "12345-" plus 300 chars
    const bool printedOk =
        printedLen == kPrintedLen && std::strncmp(printed, "12345-", 6) == 0 && std::strcmp(printed + 6, original) == 0;
    ICHECK(printedOk, "asprintf did not produce \"12345-\" plus the original string");
    itest::Blocks().CheckAll();
    LibcFree(printed);
    itest::Blocks().CheckAll();
}

void CheckGetlineCase()
{
    constexpr size_t kLineCount = 200;
    // line i carries (i % 100) * 50 + 1 chars, so the longest line is 4951
    // chars and getline must grow its buffer far past its first allocation
    constexpr size_t kLineLengthStep = 50;
    constexpr size_t kLongestLine = (100 - 1) * kLineLengthStep + 1;

    std::string text;
    for (size_t i = 0; i < kLineCount; i++)
    {
        const size_t bodyLen = (i % 100) * kLineLengthStep + 1;
        for (size_t j = 0; j < bodyLen; j++)
        {
            text.push_back(static_cast<char>('a' + static_cast<int>((i + j) % 26)));
        }
        text.push_back('\n');
    }

    FILE* stream = fmemopen(text.data(), text.size(), "r");
    ICHECK(stream != nullptr, "fmemopen failed");
    itest::Blocks().CheckAll();

    char* line = nullptr;
    size_t lineCap = 0;
    size_t offset = 0;
    size_t linesRead = 0;
    for (;;)
    {
        errno = 0;
        const ssize_t got = getline(&line, &lineCap, stream);
        if (got == -1)
        {
            break;
        }
        const size_t newlineAt = text.find('\n', offset);
        ICHECK(newlineAt != std::string::npos, "getline read more lines than the text holds");
        const size_t lineLen = newlineAt - offset + 1;
        const size_t gotLen = static_cast<size_t>(got);
        ICHECK(gotLen == lineLen, "getline returned the wrong line length");
        ICHECK(std::memcmp(line, text.data() + offset, lineLen) == 0, "getline returned the wrong line content");
        offset = newlineAt + 1;
        linesRead++;
        itest::Blocks().CheckAll();
    }
    ICHECK(errno == 0, "getline failed before the end of the stream");
    const bool allLines = linesRead == kLineCount && offset == text.size() && lineCap >= kLongestLine + 1;
    ICHECK(allLines, "getline did not read every line of the text");

    ICHECK(std::ferror(stream) == 0, "the fmemopen stream ended in an error");
    ICHECK(std::fclose(stream) == 0, "fclose on the fmemopen stream failed");
    itest::Blocks().CheckAll();
    LibcFree(line);
    itest::Blocks().CheckAll();
}

// Builds field j of record i: it names itself with a "r<record>-f<field>-"
// prefix and carries filler chars, a pure function of the indices; the filler
// never holds the delimiter.
void BuildField(size_t record, size_t field, std::string& out)
{
    char prefix[24];
    const int prefixLen = std::snprintf(prefix, sizeof(prefix), "r%zu-f%zu-", record, field);
    const bool prefixOk = prefixLen > 0 && static_cast<size_t>(prefixLen) < sizeof(prefix);
    ICHECK(prefixOk, "the field prefix did not fit");
    out.append(prefix);
    const size_t bodyLen = ((record * kGetDelimFieldCount + field) % 25) * kGetDelimFieldStep + 1;
    for (size_t k = 0; k < bodyLen; k++)
    {
        out.push_back(static_cast<char>('a' + static_cast<int>((record + field + k) % 26)));
    }
}

void CheckGetDelimCase()
{
    // 100 records of three fields, every field closed by the ';' getdelim is
    // called with: getdelim knows no record boundary, so a record is three
    // consecutive reads, not a newline
    std::string text;
    for (size_t i = 0; i < kGetDelimRecordCount; i++)
    {
        for (size_t j = 0; j < kGetDelimFieldCount; j++)
        {
            BuildField(i, j, text);
            text.push_back(';');
        }
    }

    FILE* stream = fmemopen(text.data(), text.size(), "r");
    ICHECK(stream != nullptr, "fmemopen failed");
    itest::Blocks().CheckAll();

    char* field = nullptr;
    size_t fieldCap = 0;
    size_t offset = 0;
    size_t record = 0;
    size_t fieldIndex = 0;
    size_t fieldsRead = 0;
    for (;;)
    {
        errno = 0;
        const ssize_t got = getdelim(&field, &fieldCap, ';', stream);
        if (got == -1)
        {
            break;
        }
        const size_t delimAt = text.find(';', offset);
        ICHECK(delimAt != std::string::npos, "getdelim read more fields than the text holds");
        const size_t fieldLen = delimAt - offset + 1;
        const size_t gotLen = static_cast<size_t>(got);
        ICHECK(gotLen == fieldLen, "getdelim returned the wrong field length");
        ICHECK(field[fieldLen - 1] == ';', "getdelim did not stop at the delimiter");
        char prefix[24];
        const int prefixLen = std::snprintf(prefix, sizeof(prefix), "r%zu-f%zu-", record, fieldIndex);
        ICHECK(prefixLen > 0, "the expected field prefix did not fit");
        const auto prefixBytes = static_cast<size_t>(prefixLen);
        const bool rightField = fieldLen >= prefixBytes && std::memcmp(field, prefix, prefixBytes) == 0;
        ICHECK(rightField, "getdelim returned the wrong field of the stream");
        ICHECK(std::memcmp(field, text.data() + offset, fieldLen) == 0, "getdelim returned the wrong field content");
        offset = delimAt + 1;
        fieldsRead++;
        fieldIndex++;
        if (fieldIndex == kGetDelimFieldCount)
        {
            fieldIndex = 0;
            record++;
        }
        itest::Blocks().CheckAll();
    }
    ICHECK(errno == 0, "getdelim failed before the end of the stream");
    // the buffer must hold the longest field with its delimiter and the NUL
    const bool allFields = fieldsRead == kGetDelimRecordCount * kGetDelimFieldCount && offset == text.size() &&
                           fieldCap >= kGetDelimLongestBody + 2;
    ICHECK(allFields, "getdelim did not read every field of the text");

    ICHECK(std::ferror(stream) == 0, "the fmemopen stream ended in an error");
    ICHECK(std::fclose(stream) == 0, "fclose on the fmemopen stream failed");
    itest::Blocks().CheckAll();
    LibcFree(field);
    itest::Blocks().CheckAll();
}

void CheckMemstreamCase()
{
    char* buffer = nullptr;
    size_t streamSize = 0;
    FILE* stream = open_memstream(&buffer, &streamSize);
    ICHECK(stream != nullptr, "open_memstream failed");
    itest::Blocks().CheckAll();

    char chunk[kChunkBytes + 1] = {};
    size_t total = 0;
    for (int i = 0; i < kChunkCount; i++)
    {
        BuildChunk(i, chunk);
        const size_t written = std::fwrite(chunk, 1, kChunkLen, stream);
        ICHECK(written == kChunkLen, "fwrite into the memstream wrote fewer bytes");
        total += kChunkLen;
        ICHECK(std::fflush(stream) == 0, "fflush on the memstream failed");
        // open_memstream publishes its size and buffer only on flush
        ICHECK(streamSize == total, "the memstream size does not match the bytes written");
        itest::Blocks().CheckAll();
    }

    ICHECK(std::fclose(stream) == 0, "fclose on the memstream failed");
    itest::Blocks().CheckAll();
    ICHECK(buffer != nullptr, "open_memstream left the buffer null");
    // the last chunk again: BuildChunk is a pure function of the index
    BuildChunk(kChunkCount - 1, chunk);
    const bool memstreamKept = streamSize == total && std::strstr(buffer, chunk) != nullptr;
    ICHECK(memstreamKept, "the memstream lost the written chunks");
    ICHECK(std::strlen(buffer) == total, "the memstream buffer does not hold exactly the bytes written");
    LibcFree(buffer);
    itest::Blocks().CheckAll();
}

void CheckPathCase()
{
    char* resolved = realpath("/proc/self/exe", nullptr);
    ICHECK(resolved != nullptr, "realpath(/proc/self/exe) failed");
    ICHECK(resolved[0] == '/', "realpath did not return an absolute path");
    itest::Blocks().CheckAll();
    LibcFree(resolved);
    itest::Blocks().CheckAll();

    char* cwd = getcwd(nullptr, 0);
    ICHECK(cwd != nullptr, "getcwd(NULL, 0) failed");
    ICHECK(cwd[0] == '/', "getcwd did not return an absolute path");
    itest::Blocks().CheckAll();
    LibcFree(cwd);
    itest::Blocks().CheckAll();
}

void CheckDirCase()
{
    DIR* dir = opendir("/proc/self");
    ICHECK(dir != nullptr, "opendir(/proc/self) failed");
    itest::Blocks().CheckAll();

    bool sawExe = false;
    size_t entries = 0;
    for (;;)
    {
        errno = 0;
        const dirent* entry = readdir(dir);
        if (entry == nullptr)
        {
            break;
        }
        entries++;
        if (std::strcmp(entry->d_name, "exe") == 0)
        {
            sawExe = true;
        }
        itest::Blocks().CheckAll();
    }
    ICHECK(errno == 0, "readdir failed before the end of the directory");
    const bool dirRead = sawExe && entries > 1;
    ICHECK(dirRead, "readdir(/proc/self) did not list the directory contents");

    ICHECK(closedir(dir) == 0, "closedir failed");
    itest::Blocks().CheckAll();

    glob_t matches{};
    const int globRc = glob("/proc/self/fd/*", 0, nullptr, &matches);
    ICHECK(globRc == 0, "glob(/proc/self/fd/*) failed");
    ICHECK(matches.gl_pathc >= 1, "glob found no entries");
    ICHECK(matches.gl_pathv != nullptr, "glob left the path list null");
    for (size_t i = 0; i < matches.gl_pathc; i++)
    {
        ICHECK(matches.gl_pathv[i] != nullptr, "glob produced a null path");
        ICHECK(matches.gl_pathv[i][0] != '\0', "glob produced an empty path");
    }
    itest::Blocks().CheckAll();
    globfree(&matches);
    itest::Blocks().CheckAll();
}

void CheckRegexScandirCase()
{
    regex_t regex{};
    const int compRc = regcomp(&regex, "a[bc]+d", REG_EXTENDED);
    ICHECK(compRc == 0, "regcomp(a[bc]+d) failed");
    itest::Blocks().CheckAll();

    regmatch_t match{};
    const int execRc = regexec(&regex, "abcbcd", 1, &match, 0);
    ICHECK(execRc == 0, "regexec(abcbcd) did not match");
    const bool matchRange = match.rm_so == 0 && match.rm_eo == 6;
    ICHECK(matchRange, "regexec matched the wrong range");
    itest::Blocks().CheckAll();
    regfree(&regex);
    itest::Blocks().CheckAll();

    dirent** names = nullptr;
    const int nameCount = scandir("/proc/self/fd", &names, nullptr, nullptr);
    ICHECK(nameCount >= 1, "scandir(/proc/self/fd) found no entries");
    ICHECK(names != nullptr, "scandir left the name list null");
    for (int i = 0; i < nameCount; i++)
    {
        ICHECK(names[i] != nullptr, "scandir produced a null entry");
        ICHECK(names[i]->d_name[0] != '\0', "scandir produced an empty name");
    }
    itest::Blocks().CheckAll();
    for (int i = 0; i < nameCount; i++)
    {
        LibcFree(names[i]);
    }
    // scandir allocates the pointer array itself, separately from its entries.
    LibcFree(static_cast<void*>(names)); // NOLINT(bugprone-multi-level-implicit-pointer-conversion)
    itest::Blocks().CheckAll();
}

void CheckLocaleCase()
{
    // C.UTF-8 may be missing on a stripped machine: null is allowed, and the
    // rest of the case runs either way
    char* localeName = std::setlocale(LC_ALL, "C.UTF-8");
    if (localeName != nullptr)
    {
        ICHECK(localeName[0] != '\0', "setlocale returned an empty locale name");
    }
    itest::Blocks().CheckAll();

    std::tm brokenDown{};
    brokenDown.tm_year = 2026 - 1900;
    brokenDown.tm_mon = 10;
    brokenDown.tm_mday = 25;
    brokenDown.tm_hour = 12;
    brokenDown.tm_min = 34;
    brokenDown.tm_sec = 56;
    char formatted[128];
    const size_t formattedLen = std::strftime(formatted, sizeof(formatted), "%Y-%m-%d %H:%M:%S", &brokenDown);
    const bool timeOk = formattedLen == 19 && std::strcmp(formatted, "2026-11-25 12:34:56") == 0;
    ICHECK(timeOk, "strftime produced the wrong text");
    itest::Blocks().CheckAll();

    // the exact decimal expansion of 1.0/3.0 past the leading 3s is a property
    // of the double, so the digits are checked for shape, not for all being 3
    char digits[512];
    const int digitsLen = std::snprintf(digits, sizeof(digits), "%.*f", 200, 1.0 / 3.0);
    const bool digitsShape = digitsLen == 202 && digits[0] == '0' && digits[1] == '.';
    ICHECK(digitsShape, "the long snprintf did not produce 0. plus 200 digits");
    bool digitsOk = true;
    for (int i = 2; i < digitsLen; i++)
    {
        digitsOk = digitsOk && std::isdigit(static_cast<uint8_t>(digits[i])) != 0;
    }
    bool leadingThrees = true;
    for (int i = 2; i < 12; i++)
    {
        leadingThrees = leadingThrees && digits[i] == '3';
    }
    const bool digitsAll = digitsOk && leadingThrees;
    ICHECK(digitsAll, "the long snprintf did not produce the digits of 1.0/3.0");
    itest::Blocks().CheckAll();
}

// Fills the first len bytes of piece with printable chars: a pure function of
// the absolute payload offset start.
void BuildPayloadPiece(size_t start, char* piece, size_t len)
{
    for (size_t i = 0; i < len; i++)
    {
        piece[i] = static_cast<char>('a' + static_cast<int>((start + i) % 26));
    }
}

void CheckFopenSetvbufCase()
{
    // the file lives under /tmp and its name ends in the process id, so two
    // runs of the suite cannot collide on it
    char path[64];
    const int pathLen = std::snprintf(path, sizeof(path), "/tmp/itest_libc_fopen_%d", static_cast<int>(getpid()));
    const bool pathOk = pathLen > 0 && static_cast<size_t>(pathLen) < sizeof(path);
    ICHECK(pathOk, "the fopen file path did not fit");

    FILE* file = std::fopen(path, "w+e");
    ICHECK(file != nullptr, "fopen of the file under /tmp failed");
    itest::Blocks().CheckAll();

    // the 4 KiB buffer stdio fills and uses itself must not enter the ledger:
    // plain malloc here, freed after fclose below
    constexpr size_t kBufferBytes = 4096;
    char* streamBuffer = static_cast<char*>(malloc(kBufferBytes)); // NOLINT(cppcoreguidelines-no-malloc)
    ICHECK(streamBuffer != nullptr, "malloc for the setvbuf buffer returned nullptr");
    ICHECK(std::setvbuf(file, streamBuffer, _IOFBF, kBufferBytes) == 0, "setvbuf on the file failed");
    itest::Blocks().CheckAll();

    // about 20 KiB in 1 KiB pieces, so the 4 KiB buffer is exhausted and
    // flushed five times plus a remainder
    constexpr size_t kPieceBytes = 1024;
    constexpr size_t kPayloadBytes = 5 * kBufferBytes + 1234;
    char piece[kPieceBytes];
    size_t written = 0;
    while (written < kPayloadBytes)
    {
        const size_t pieceLen = std::min(kPieceBytes, kPayloadBytes - written);
        BuildPayloadPiece(written, piece, pieceLen);
        const size_t wrote = std::fwrite(piece, 1, pieceLen, file);
        ICHECK(wrote == pieceLen, "fwrite into the file wrote fewer bytes");
        written += pieceLen;
        itest::Blocks().CheckAll();
    }

    ICHECK(std::fflush(file) == 0, "fflush on the file failed");
    constexpr int64_t kPayloadLen = static_cast<int64_t>(kPayloadBytes);
    const int64_t endPos = std::ftell(file);
    ICHECK(endPos == kPayloadLen, "the file did not keep the whole payload");
    ICHECK(std::fseek(file, 0, SEEK_SET) == 0, "fseek to the start of the file failed");
    itest::Blocks().CheckAll();

    size_t readTotal = 0;
    while (readTotal < kPayloadBytes)
    {
        const size_t pieceLen = std::min(kPieceBytes, kPayloadBytes - readTotal);
        const size_t readCount = std::fread(piece, 1, pieceLen, file);
        ICHECK(readCount == pieceLen, "fread from the file read fewer bytes");
        char expected[kPieceBytes];
        BuildPayloadPiece(readTotal, expected, pieceLen);
        ICHECK(std::memcmp(piece, expected, pieceLen) == 0, "the file did not keep the payload byte for byte");
        readTotal += pieceLen;
        itest::Blocks().CheckAll();
    }

    ICHECK(std::fclose(file) == 0, "fclose on the file failed");
    itest::Blocks().CheckAll();
    free(streamBuffer); // NOLINT(cppcoreguidelines-no-malloc)
    itest::Blocks().CheckAll();
    // remove before the check: a failed check must not leave the file behind
    const int removed = std::remove(path);
    ICHECK(removed == 0, "removing the file under /tmp failed");
    itest::Blocks().CheckAll();
}

void CheckTmpfileFnmatchReallocCase()
{
    FILE* tmp = tmpfile();
    ICHECK(tmp != nullptr, "tmpfile failed");
    itest::Blocks().CheckAll();

    constexpr char payload[] = "memhawk tmpfile payload\n";
    constexpr size_t payloadLen = std::size(payload) - 1; // without the terminating NUL
    const size_t written = std::fwrite(payload, 1, payloadLen, tmp);
    ICHECK(written == payloadLen, "fwrite into the tmpfile wrote fewer bytes");
    ICHECK(std::fflush(tmp) == 0, "fflush on the tmpfile failed");
    constexpr int64_t kPayloadLen = static_cast<int64_t>(payloadLen);
    const int64_t endPos = std::ftell(tmp);
    ICHECK(endPos == kPayloadLen, "the tmpfile did not keep the payload");
    ICHECK(std::fseek(tmp, 0, SEEK_SET) == 0, "fseek to the start of the tmpfile failed");
    char readBack[payloadLen] = {};
    const size_t readCount = std::fread(readBack, 1, payloadLen, tmp);
    ICHECK(readCount == payloadLen, "fread from the tmpfile read fewer bytes");
    ICHECK(std::memcmp(readBack, payload, payloadLen) == 0, "the tmpfile did not keep the payload");
    itest::Blocks().CheckAll();
    ICHECK(std::fclose(tmp) == 0, "fclose on the tmpfile failed");
    itest::Blocks().CheckAll();

    // "*.t?t" needs a literal '.', a 't', any byte and a 't': "a.txt" matches,
    // the bare word "test" has no dot and must not match
    ICHECK(fnmatch("*.t?t", "a.txt", 0) == 0, "fnmatch(*.t?t, a.txt) did not match");
    ICHECK(fnmatch("*.t?t", "test", 0) == FNM_NOMATCH, "fnmatch(*.t?t, test) matched a name without a dot");
    itest::Blocks().CheckAll();

#ifdef __GLIBC_PREREQ
#if __GLIBC_PREREQ(2, 26)
    // reallocarray is an allocator call, not a libc function handing memory
    // back: its block is verified with a local pattern and stays out of the
    // ledger, which holds the ten neighbours only.
    constexpr size_t kFirstCount = 6;
    constexpr size_t kGrownCount = 12;
    constexpr size_t kElement = 40;
    void* arrayPtr = reallocarray(nullptr, kFirstCount, kElement);
    ICHECK(arrayPtr != nullptr, "reallocarray(nullptr, 6, 40) returned nullptr");
    auto* arrayBytes = static_cast<uint8_t*>(arrayPtr);
    for (size_t i = 0; i < kFirstCount * kElement; i++)
    {
        arrayBytes[i] = static_cast<uint8_t>(i * 7U + 3U);
    }
    itest::Blocks().CheckAll();

    void* grown = reallocarray(arrayPtr, kGrownCount, kElement);
    ICHECK(grown != nullptr, "reallocarray(12, 40) returned nullptr");
    auto* grownBytes = static_cast<uint8_t*>(grown);
    bool kept = true;
    for (size_t i = 0; i < kFirstCount * kElement; i++)
    {
        kept = kept && grownBytes[i] == static_cast<uint8_t>(i * 7U + 3U);
    }
    ICHECK(kept, "reallocarray did not preserve the bytes of the original block");
    itest::Blocks().CheckAll();
    free(grown); // NOLINT(cppcoreguidelines-no-malloc)
#endif
#endif
    itest::Blocks().CheckAll();
}

} // namespace

int RunLibcAllocators()
{
    AllocateNeighbours();
    CheckStrDupCase();
    CheckGetlineCase();
    CheckGetDelimCase();
    CheckMemstreamCase();
    CheckPathCase();
    CheckDirCase();
    CheckRegexScandirCase();
    CheckLocaleCase();
    CheckFopenSetvbufCase();
    CheckTmpfileFnmatchReallocCase();
    FreeNeighbours();

    ICHECK(itest::Blocks().Count() == 0, "the ledger is not empty at the end");
    return EXIT_SUCCESS;
}

} // namespace itest::workload
