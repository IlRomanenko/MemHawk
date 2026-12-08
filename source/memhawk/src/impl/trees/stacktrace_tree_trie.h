#pragma once

#include "macros.h"
#include "tag_type.h"
#include "trace_id.h"

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <absl/hash/hash.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <deque>
#include <iterator>
#include <span>

namespace memhawk::trees
{

struct PathKey
{
    // TODO: replace with compressed vptr and moduleId
    // uint32_t vptr{};
    // uint32_t moduleId{};
    uint64_t value{};

    auto operator<=>(const PathKey&) const noexcept = default;

    template <typename H>
    friend H AbslHashValue(H state, const PathKey& v)
    {
        return H::combine(std::move(state), v.value);
    }
};

// template <typename PathKey>
class TrieStacktraceTree
{
public:
    using NodeId = AlgebraicTagType<struct CompressedTrieNode, uint32_t>;

    struct Stats
    {
        size_t nodes{};
        size_t pathElements{};
        size_t edges{};
    };

    explicit TrieStacktraceTree(uint32_t capacity = TraceId::OverflowTraceId) : m_capacity(capacity)
    {
        assert(capacity >= 1);
        m_nodes.push_back(Node{});
    }

    NodeId Append(std::span<const PathKey> path)
    {
        NodeId parent(0);
        NodeId node(0);

        while (!path.empty())
        {
            const auto [matched, splittedNode] = SplitPath(parent, node, path);
            // couldn't match prefix -> capacity exceeded, return parent node as the last matched prefix
            if (unlikely(!splittedNode))
            {
                return parent;
            }
            node = *splittedNode;
            path = path.subspan(matched);
            if (path.empty())
            {
                break;
            }

            const auto key = path.front();
            auto it = m_edges.find({node, key});
            if (it == m_edges.end())
            {
                if (unlikely(m_nodes.size() >= m_capacity))
                {
                    return node;
                }
                const auto nextNodeId = NodeId{static_cast<uint32_t>(m_nodes.size())};
                m_nodes.emplace_back(Node{
                    .path = CreatePath(path),
                    .parent = node,
                });
                it = m_edges.insert({{node, key}, nextNodeId}).first;
            }
            parent = node;
            node = it->second;
        }
        return node;
    }

    void GetTrace(NodeId nodeId, std::vector<PathKey>& result)
    {
        const auto root = NodeId(0);
        result.clear();
        while (nodeId != root)
        {
            const auto& node = m_nodes[nodeId.value()];
            std::ranges::reverse_copy(DequeSpan{m_paths, node.path}, std::back_inserter(result));
            nodeId = node.parent;
        }
        std::ranges::reverse(result);
    }

    Stats GetStats() const
    {
        const auto stats = Stats{
            .nodes = m_nodes.size(),
            .pathElements = m_paths.size(),
            .edges = m_edges.size(),
        };
        return stats;
    }

protected:
    struct PathSpan
    {
        uint32_t begin{};
        uint32_t end{};

        size_t size() const
        {
            return end - begin;
        }

        PathSpan offset(uint32_t count) const
        {
            assert(begin + count <= end);
            return PathSpan{
                .begin = begin + count,
                .end = end,
            };
        }

        PathSpan first(uint32_t count) const
        {
            assert(begin + count <= end);
            return PathSpan{
                .begin = begin,
                .end = begin + count,
            };
        }
    };

    struct Node
    {
        PathSpan path;
        NodeId parent;
    };

private:
    template <typename T>
    class DequeSpan
    {
    public:
        explicit DequeSpan(const std::deque<T>& data, PathSpan path) : m_data{data}, m_span{path}
        {
        }

        size_t size() const
        {
            return m_span.size();
        }

        const T& operator[](size_t i) const
        {
            return m_data[m_span.begin + i];
        }

        std::deque<T>::const_iterator begin() const
        {
            return m_data.begin() + m_span.begin;
        }

        std::deque<T>::const_iterator end() const
        {
            return m_data.begin() + m_span.end;
        }

    private:
        const std::deque<T>& m_data;
        PathSpan m_span;
    };

    PathSpan CreatePath(std::span<const PathKey> path)
    {
        const auto begin = static_cast<uint32_t>(m_paths.size());
        std::ranges::copy(path, std::back_inserter(m_paths));
        const auto end = static_cast<uint32_t>(m_paths.size());
        return PathSpan{
            .begin = begin,
            .end = end,
        };
    }

    std::pair<uint32_t, std::optional<NodeId>> SplitPath(NodeId parentNodeId, NodeId currentNodeId,
                                                         std::span<const PathKey> path)
    {
        auto& node = m_nodes[currentNodeId.value()];
        const auto& nodePath = node.path;
        const auto& nodeSpan = DequeSpan(m_paths, nodePath);
        uint32_t matched = 0;
        const uint32_t maxMatched = std::min(path.size(), nodePath.size());

        for (; matched < maxMatched; matched++)
        {
            if (path[matched] != nodeSpan[matched])
            {
                break;
            }
        }

        // full path matched - nothing to split
        if (matched == nodePath.size())
        {
            return {matched, {currentNodeId}};
        }
        assert(matched >= 1);

        const auto firstKey = path.front();

        // [<matched prefix>, key, <leftover suffix>]
        const auto key = m_paths[nodePath.begin + matched];

        PathSpan matchedSpan = nodePath.first(matched);
        PathSpan leftoverSpan = nodePath.offset(matched);

        if (m_nodes.size() >= m_capacity)
        {
            return {0, std::nullopt};
        }
        const auto splittedNodeId = NodeId{static_cast<uint32_t>(m_nodes.size())};
        auto& splittedNode = m_nodes.emplace_back();

        // relink edge from parentNodeId to splittedNode
        // preserve original node, just shrink matchedSpan
        if (m_edges.contains({parentNodeId, firstKey}))
        {
            m_edges[{parentNodeId, firstKey}] = splittedNodeId;
        }
        m_edges[{splittedNodeId, key}] = currentNodeId;

        // new prefix node
        splittedNode.path = matchedSpan;
        splittedNode.parent = parentNodeId;
        // leftover
        node.path = leftoverSpan;
        node.parent = splittedNodeId;

        return {matched, {splittedNodeId}};
    }

protected:
    uint32_t m_capacity{};
    // must be deque: SplitPath holds a node reference across emplace_back
    std::deque<Node> m_nodes;
    std::deque<PathKey> m_paths;
    absl::flat_hash_map<std::pair<NodeId, PathKey>, NodeId> m_edges;
};

} // namespace memhawk::trees
