#include "../../contract/itest_support.h"
#include "proto/snapshot.pb.h"

#include <array>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include <zstd.h>

namespace
{

struct Summary
{
    int64_t bytes{};
    int64_t active{};
    int64_t overhead{};
    uint64_t allocations{};
    uint64_t allocatedBytes{};

    bool operator==(const Summary&) const = default;
};

Summary ReadSummary(const memhawk::proto::AllocSummary& summary)
{
    return {summary.size(), summary.active(), summary.overhead(), summary.totalcount(), summary.totalbytes()};
}

template <typename T>
void AddCounter(T& total, T value)
{
    ICHECK(!__builtin_add_overflow(total, value, &total), "a process total exceeds its counter range");
}

// The writer emits one ProcessInfo followed by snapshots. Each record has an
// eight-byte big-endian length and one Zstandard-compressed protobuf message.
bool ReadFrame(std::ifstream& input, google::protobuf::MessageLite& message)
{
    std::array<uint8_t, 8> prefix{};
    input.read(reinterpret_cast<char*>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
    if (input.eof() && input.gcount() == 0)
    {
        return false;
    }
    ICHECK(input.good(), "truncated protobuf record length");

    uint64_t frameSize = 0;
    for (uint8_t byte : prefix)
    {
        frameSize = (frameSize << 8U) | byte;
    }
    constexpr uint64_t maxRecordSize = uint64_t{16} << 20U;
    ICHECK(frameSize > 0, "empty compressed protobuf record");
    ICHECK(frameSize <= maxRecordSize, "compressed protobuf record exceeds the test size bound");
    std::vector<char> compressed(static_cast<size_t>(frameSize));
    input.read(compressed.data(), static_cast<std::streamsize>(compressed.size()));
    ICHECK(input.good(), "truncated compressed protobuf record");

    const auto size = ZSTD_getFrameContentSize(compressed.data(), compressed.size());
    ICHECK(size <= maxRecordSize, "invalid decompressed protobuf record size");
    std::vector<char> decoded(static_cast<size_t>(size));
    const size_t result = ZSTD_decompress(decoded.data(), decoded.size(), compressed.data(), compressed.size());
    ICHECK(!ZSTD_isError(result), "invalid compressed protobuf record");
    ICHECK(result == decoded.size(), "mismatched decompressed protobuf record size");
    ICHECK(message.ParseFromArray(decoded.data(), static_cast<int>(decoded.size())), "cannot parse protobuf record");
    return true;
}

using TraceKey = std::pair<memhawk::proto::TraceKind, uint32_t>;
using Traces = std::map<TraceKey, Summary>;

TraceKey ReadTraceId(const memhawk::proto::TraceId& trace)
{
    ICHECK(memhawk::proto::TraceKind_IsValid(trace.kind()), "unknown protobuf trace kind");
    return {trace.kind(), trace.value()};
}

// The writer rounds each count per trace and rounds the process total
// independently. Allow up to half a unit per trace for that difference.
template <typename T>
bool SameUpToRounding(T summed, T reported, size_t traces)
{
    const T tolerance = static_cast<T>(traces / 2);
    return (summed > reported ? summed - reported : reported - summed) <= tolerance;
}

Traces ReadProfile(const char* path, bool sampled)
{
    std::ifstream input(path, std::ios::binary);
    ICHECK(input.is_open(), "cannot open the protobuf profile");
    memhawk::proto::ProcessInfo process;
    ICHECK(ReadFrame(input, process), "missing process header");
    ICHECK(process.pid() != 0, "missing process ID in the profile header");
    ICHECK(process.formatversion() == 1, "unexpected protobuf format version");
    ICHECK(process.samplingintervalbytes() == (sampled ? 32U : 0U), "unexpected protobuf sampling interval");
    if (process.has_timezone())
    {
        ICHECK(!process.timezone().name().empty(), "a capture time zone is missing its name");
    }

    Traces traces;
    std::set<TraceKey> stacktraces;
    std::unordered_set<uint32_t> pointers;
    constexpr TraceKey UnresolvedTrace{memhawk::proto::TraceKind::Application, 0};
    memhawk::proto::Snapshot snapshot;
    uint64_t frames = 0;
    bool finished = false;
    while (ReadFrame(input, snapshot))
    {
        // Only the dump that profiling stops with is marked finished.
        ICHECK(!finished, "a protobuf snapshot before the last one is marked finished");
        finished = snapshot.profilingstate() == memhawk::proto::ProfilingState::Finished;
        ++frames;
        ICHECK(snapshot.sequenceid() == frames, "nonconsecutive protobuf snapshot sequence");
        ICHECK(snapshot.has_total(), "a protobuf snapshot is missing its process total");
        for (const auto& pointer : snapshot.ptrids())
        {
            ICHECK(pointers.insert(pointer.ptrid()).second, "a pointer ID is defined more than once");
        }
        for (const auto& stacktrace : snapshot.stacktraces())
        {
            ICHECK(stacktrace.has_traceid(), "a stacktrace definition is missing its trace ID");
            ICHECK(stacktraces.insert(ReadTraceId(stacktrace.traceid())).second,
                   "a trace ID is defined more than once");
            for (const uint32_t pointerId : stacktrace.ptrid())
            {
                ICHECK(pointers.contains(pointerId), "a stacktrace references an undefined pointer ID");
            }
        }

        std::set<TraceKey> changed;
        for (const auto& entry : snapshot.changed())
        {
            ICHECK(entry.has_traceid(), "a changed trace is missing its trace ID");
            ICHECK(entry.has_actual(), "a changed trace is missing its summary");
            const auto trace = ReadTraceId(entry.traceid());
            ICHECK(changed.insert(trace).second, "a trace is repeated in one snapshot");
            // The internal tracker can report an overflow ID without a stacktrace.
            if (trace.first == memhawk::proto::TraceKind::Application && trace != UnresolvedTrace)
            {
                ICHECK(stacktraces.contains(trace), "a changed application trace is missing its definition");
            }
            // A changed row is cumulative for its trace.
            traces.insert_or_assign(trace, ReadSummary(entry.actual()));
        }

        Summary total;
        for (const auto& [id, trace] : traces)
        {
            AddCounter(total.bytes, trace.bytes);
            AddCounter(total.active, trace.active);
            AddCounter(total.overhead, trace.overhead);
            AddCounter(total.allocations, trace.allocations);
            AddCounter(total.allocatedBytes, trace.allocatedBytes);
        }
        const Summary reported = ReadSummary(snapshot.total());
        const bool consistent =
            total.bytes == reported.bytes && total.overhead == reported.overhead &&
            total.allocatedBytes == reported.allocatedBytes &&
            (sampled ? SameUpToRounding(total.active, reported.active, traces.size()) &&
                           SameUpToRounding(total.allocations, reported.allocations, traces.size())
                     : total.active == reported.active && total.allocations == reported.allocations);
        if (!consistent)
        {
            std::fprintf(stderr,
                         "Sum of the trace summaries (live, active, overhead, count, bytes): "
                         "%" PRId64 "/%" PRId64 "/%" PRId64 "/%" PRIu64 "/%" PRIu64 "\n",
                         total.bytes, total.active, total.overhead, total.allocations, total.allocatedBytes);
        }
        ICHECK(consistent, "the process total differs from the sum of the trace summaries");
    }
    ICHECK(frames >= 2, "missing final allocation snapshot");
    ICHECK(finished, "the last protobuf snapshot is not marked finished");
    return traces;
}

template <size_t N>
void CheckTraces(const Traces& traces, const char* report, const std::array<Summary, N>& expected)
{
    std::istringstream ids(report);
    std::string marker;
    ICHECK(ids >> marker && marker == "PROFILE_RECORD", "missing workload trace report");
    std::unordered_set<uint32_t> seen;
    for (const Summary& want : expected)
    {
        uint32_t id = 0;
        ICHECK(ids >> id, "too few trace IDs in the workload report");
        ICHECK(id != 0, "the workload reported a zero trace ID");
        ICHECK(seen.insert(id).second, "the workload reported a repeated trace ID");
        const auto found = traces.find({memhawk::proto::TraceKind::Application, id});
        ICHECK(found != traces.end(), "a workload trace is missing from the profile");
        const Summary& got = found->second;
        if (got != want)
        {
            std::fprintf(stderr,
                         "Trace %" PRIu32 " expected (live, active, overhead, count, bytes): "
                         "%" PRId64 "/%" PRId64 "/%" PRId64 "/%" PRIu64 "/%" PRIu64 "\n",
                         id, want.bytes, want.active, want.overhead, want.allocations, want.allocatedBytes);
            itest::FailFormatted(__FILE__, __LINE__,
                                 "trace %" PRIu32 " recorded %" PRId64 "/%" PRId64 "/%" PRId64 "/%" PRIu64 "/%" PRIu64,
                                 id, got.bytes, got.active, got.overhead, got.allocations, got.allocatedBytes);
        }
    }
    ICHECK(!(ids >> marker), "unexpected field in the workload trace report");
}

// A ledger the workload prints for the traces it recorded: "<tag> trace count bytes active
// liveBytes liveOverhead ...". Every trace's five counters must equal the final snapshot.
void CheckLedger(const Traces& traces, const char* report, std::string_view tag, size_t minimum)
{
    std::istringstream records(report);
    std::string found;
    ICHECK(records >> found && found == tag, "missing workload ledger");
    std::unordered_set<uint32_t> seen;
    while (records >> std::ws && !records.eof())
    {
        uint32_t id{};
        ICHECK(static_cast<bool>(records >> id), "invalid trace ID in the workload ledger");
        ICHECK(id != 0, "invalid trace ID in the workload ledger");
        ICHECK(seen.insert(id).second, "duplicate trace ID in the workload ledger");
        Summary expected;
        ICHECK(records >> expected.allocations >> expected.allocatedBytes >> expected.active >> expected.bytes >>
                   expected.overhead,
               "incomplete workload ledger");
        const auto actual = traces.find({memhawk::proto::TraceKind::Application, id});
        ICHECK(actual != traces.end(), "an application trace of the workload ledger is missing from the profile");
        if (actual->second != expected)
        {
            itest::FailFormatted(__FILE__, __LINE__,
                                 "trace %" PRIu32 " differs from its ledger "
                                 "(live bytes, active, overhead, count, bytes): "
                                 "%" PRId64 "/%" PRId64 "/%" PRId64 "/%" PRIu64 "/%" PRIu64 " expected %" PRId64
                                 "/%" PRId64 "/%" PRId64 "/%" PRIu64 "/%" PRIu64,
                                 id, actual->second.bytes, actual->second.active, actual->second.overhead,
                                 actual->second.allocations, actual->second.allocatedBytes, expected.bytes,
                                 expected.active, expected.overhead, expected.allocations, expected.allocatedBytes);
        }
    }
    ICHECK(seen.size() >= minimum, "missing application traces");
}

} // namespace

int main(int argc, char** argv)
{
    itest::Init("itest_profile_proto_check");
    ICHECK(argc == 4, "expected profile path, scenario and workload trace IDs");
    const std::string_view scenario(argv[2]);
    const bool sampled = scenario == "sampling";
    const auto traces = ReadProfile(argv[1], sampled);
    if (sampled)
    {
        CheckLedger(traces, argv[3], "SAMPLES", 2);
        return 0;
    }
    if (scenario == "thread_churn")
    {
        // One trace for every allocation of the churned threads: a thread that could not unwind
        // gets no trace, its allocations are recorded under trace id 0, and the count of the
        // workload's trace falls.
        CheckLedger(traces, argv[3], "THREAD_CHURN", 1);
        return 0;
    }
    if (scenario == "handoff")
    {
        constexpr int64_t miB = int64_t{1} << 20U;
        CheckTraces(traces, argv[3],
                    std::array{
                        Summary{miB, 1, 16, 1, miB},
                        Summary{0, 0, 0, 1, 2 * miB},
                        Summary{0, 0, 0, 1, 3 * miB},
                        Summary{4 * miB, 1, 16, 1, 4 * miB},
                    });
    }
    else
    {
        ICHECK(scenario == "batch", "unknown protobuf accounting scenario");
        CheckTraces(traces, argv[3],
                    std::array{Summary{8216, 2, 32, 4, 12572}, Summary{513, 1, 256, 1, 513}, Summary{0, 0, 0, 1, 217}});
    }
    return 0;
}
