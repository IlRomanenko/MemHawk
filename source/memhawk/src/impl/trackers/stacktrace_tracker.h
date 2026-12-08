#pragma once

#include "config.h"
#include "i_stacktrace_tracker.h"
#include "stacktrace.h"
#include "trees/stacktrace_tree_trie.h"

#include <absl/base/internal/spinlock.h>
#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>

#include <memory>
#include <optional>

namespace memhawk
{

class StacktraceTracker : public IStacktraceTracker
{
public:
    explicit StacktraceTracker(StacktraceTrackerConfig cfg);
    ~StacktraceTracker() override;

    void PostponedConstruct();

    TraceId InsertStacktrace(const Stacktrace& trace) override;
    std::optional<Stacktrace> GetStacktraceFromId(TraceId traceId) override;

    size_t StacktracesCount() override;

    void Describe();

    void LockUnsafe();
    void UnlockUnsafe();

private:
    struct Storage
    {
        trees::TrieStacktraceTree tree;
        absl::flat_hash_set<trees::TrieStacktraceTree::NodeId> leafsId;
        std::vector<trees::PathKey> pathBuffer;
    };

    Stacktrace GetStacktrace(trees::TrieStacktraceTree::NodeId nodeId);

private:
    StacktraceTrackerConfig m_cfg;

    absl::base_internal::SpinLock m_mt;
    std::unique_ptr<Storage> m_storage;
};

} // namespace memhawk
