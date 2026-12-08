#include "stacktrace_tracker.h"

#include "config.h"
#include "logging.h"
#include "macros.h"
#include "stacktrace.h"
#include "trace_id.h"

#include <absl/base/internal/spinlock.h>
#include <boost/range/adaptor/reversed.hpp>
#include <boost/range/adaptors.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <ranges>

namespace memhawk
{

void StacktraceTracker::PostponedConstruct()
{
    m_storage = std::make_unique<Storage>();
}

size_t StacktraceTracker::StacktracesCount()
{
    const absl::base_internal::SpinLockHolder lock(&m_mt);
    return m_storage->leafsId.size();
}

StacktraceTracker::StacktraceTracker(StacktraceTrackerConfig cfg) : m_cfg{std::move(cfg)}
{
}

void StacktraceTracker::Describe()
{
    const absl::base_internal::SpinLockHolder lock(&m_mt);
    const auto stats = m_storage->tree.GetStats();
    LogInfo("StacktraceTracker: nodes: ", stats.nodes, ", edges: ", stats.edges, ", paths: ", stats.pathElements);
}

StacktraceTracker::~StacktraceTracker()
{
    if (!*m_cfg.DumpStacktraces)
    {
        return;
    }
    auto filename = logging::GetProcessLogName("external_stacktraces");
    if (m_cfg.Filename.Value().has_value())
    {
        filename = *m_cfg.Filename.Value(); // NOLINT(bugprone-unchecked-optional-access)
    }
    std::ofstream result(filename, std::ios_base::out | std::ios_base::trunc);
    result << "External stacktraces:" << "\n";
    for (const auto& traceId : m_storage->leafsId)
    {
        const auto stacktrace = GetStacktrace(traceId);
        const auto traceStr = stacktrace.Describe();
        result << "traceId: " << traceId.value() << "\n" << traceStr << "\n\n";
    }
    result.flush();
    result.close();
}

TraceId StacktraceTracker::InsertStacktrace(const Stacktrace& trace)
{
    const absl::base_internal::SpinLockHolder lock(&m_mt);
    m_storage->pathBuffer.clear();
    auto reverseView = std::ranges::reverse_view{trace.GetTrace()};
    auto filteredView =
        std::ranges::filter_view{std::move(reverseView), [](const void* ptr) { return ptr != nullptr; }};
    std::ranges::transform(filteredView, std::back_inserter(m_storage->pathBuffer),
                           [](const void* ptr) { return trees::PathKey{.value = reinterpret_cast<uintptr_t>(ptr)}; });
    const auto nodeId = m_storage->tree.Append(m_storage->pathBuffer);
    m_storage->leafsId.insert(nodeId);
    return TraceId{nodeId.value()};
}

std::optional<Stacktrace> StacktraceTracker::GetStacktraceFromId(TraceId traceId)
{
    const absl::base_internal::SpinLockHolder lock(&m_mt);
    if (traceId.IsInternal() || traceId.IsInvalid())
    {
        return {};
    }
    const auto value = trees::TrieStacktraceTree::NodeId{traceId.GetTraceId()};
    if (!m_storage->leafsId.contains(value))
    {
        return {};
    }
    return GetStacktrace(value);
}

Stacktrace StacktraceTracker::GetStacktrace(trees::TrieStacktraceTree::NodeId nodeId)
{
    std::array<void*, MaxUnwindDepth> trace{};
    m_storage->tree.GetTrace(nodeId, m_storage->pathBuffer);
    auto pathSpan = std::span{m_storage->pathBuffer};
    if (unlikely(pathSpan.size() > MaxUnwindDepth))
    {
        pathSpan = pathSpan.last(MaxUnwindDepth);
    }
    std::ranges::transform(std::ranges::reverse_view{pathSpan}, trace.begin(), [](const trees::PathKey& value) {
        return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(value.value));
    });
    return Stacktrace{trace.data(), pathSpan.size()};
}

void StacktraceTracker::LockUnsafe()
{
    m_mt.Lock();
}

void StacktraceTracker::UnlockUnsafe()
{
    m_mt.Unlock();
}

} // namespace memhawk
