#include "impl/trees/stacktrace_tree_trie.h"

#include <gtest/gtest.h>

#include <vector>

using namespace testing;

namespace memhawk::trees
{

using NodeId = TrieStacktraceTree::NodeId;

struct NodeInspected
{
    std::vector<PathKey> path;
    absl::flat_hash_map<PathKey, NodeId> edges;
    NodeId parent;

    bool operator==(const NodeInspected&) const = default;
};

class TrieInspector : public TrieStacktraceTree
{
public:
    using TrieStacktraceTree::TrieStacktraceTree;

    NodeInspected GetNode(NodeId nodeId) const
    {
        const auto& node = m_nodes.at(nodeId.value());
        NodeInspected result{
            .path = {m_paths.begin() + node.path.begin, m_paths.begin() + node.path.end},
            .edges = {},
            .parent = node.parent,
        };
        for (const auto& [edge, childId] : m_edges)
        {
            const auto& [parentId, key] = edge;
            if (parentId == nodeId)
            {
                result.edges.emplace(key, childId);
            }
        }
        return result;
    }

    size_t GetNodesCount() const
    {
        return m_nodes.size();
    }
};

class StacktraceTreeTrieFixture : public Test
{
public:
    void CheckFullPathToNode(TrieInspector& trie, NodeId nodeId, const std::vector<PathKey>& expected)
    {
        std::vector<PathKey> path;
        trie.GetTrace(nodeId, path);
        EXPECT_EQ(path, expected);
    }

protected:
    static constexpr NodeId Root{0};
    TrieInspector m_trie;
};

TEST_F(StacktraceTreeTrieFixture, Append_EmptyPath)
{
    EXPECT_EQ(m_trie.Append({}), Root);
    EXPECT_EQ(m_trie.GetNodesCount(), 1);

    const auto expectedRoot = NodeInspected{
        .path = {},
        .edges = {},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(Root), expectedRoot);
}

TEST_F(StacktraceTreeTrieFixture, Append_SamePath_ExpectOneCopy)
{
    const std::vector<PathKey> TestPath{{4}, {2}, {7}};
    const auto nodeId = m_trie.Append(TestPath);
    EXPECT_NE(nodeId, Root);
    EXPECT_EQ(m_trie.Append(TestPath), nodeId);
    EXPECT_EQ(m_trie.GetNodesCount(), 2);

    const auto expectedRoot = NodeInspected{
        .path = {},
        .edges = {{PathKey{4}, nodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(Root), expectedRoot);

    const auto expectedNode = NodeInspected{
        .path = TestPath,
        .edges = {},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(nodeId), expectedNode);

    CheckFullPathToNode(m_trie, nodeId, TestPath);
}

TEST_F(StacktraceTreeTrieFixture, Append_ShorterAfterLonger_PreservesIds)
{
    const std::vector<PathKey> LongerPath{{10}, {20}};
    const std::vector<PathKey> ShorterPath{{10}};
    const auto longerNodeId = m_trie.Append(LongerPath);
    const auto shorterNodeId = m_trie.Append(ShorterPath);

    EXPECT_NE(longerNodeId, shorterNodeId);
    EXPECT_EQ(m_trie.Append(LongerPath), longerNodeId);
    EXPECT_EQ(m_trie.Append(ShorterPath), shorterNodeId);
    EXPECT_EQ(m_trie.GetNodesCount(), 3);

    const auto expectedRoot = NodeInspected{
        .path = {},
        .edges = {{{10}, shorterNodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(Root), expectedRoot);

    const auto expectedShorterNode = NodeInspected{
        .path = ShorterPath,
        .edges = {{{20}, longerNodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(shorterNodeId), expectedShorterNode);

    const auto expectedLongerNode = NodeInspected{
        .path = {{20}},
        .edges = {},
        .parent = shorterNodeId,
    };
    EXPECT_EQ(m_trie.GetNode(longerNodeId), expectedLongerNode);

    CheckFullPathToNode(m_trie, longerNodeId, LongerPath);
    CheckFullPathToNode(m_trie, shorterNodeId, ShorterPath);
}

TEST_F(StacktraceTreeTrieFixture, Append_LongerAfterShorter)
{
    const std::vector<PathKey> LongerPath{{10}, {20}};
    const std::vector<PathKey> ShorterPath{{10}};
    const auto shorterNodeId = m_trie.Append(ShorterPath);
    const auto longerNodeId = m_trie.Append(LongerPath);

    EXPECT_NE(longerNodeId, shorterNodeId);
    EXPECT_EQ(m_trie.Append(ShorterPath), shorterNodeId);
    EXPECT_EQ(m_trie.Append(LongerPath), longerNodeId);
    EXPECT_EQ(m_trie.GetNodesCount(), 3);

    const auto expectedRoot = NodeInspected{
        .path = {},
        .edges = {{{10}, shorterNodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(Root), expectedRoot);

    const auto expectedShorter = NodeInspected{
        .path = ShorterPath,
        .edges = {{{20}, longerNodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(shorterNodeId), expectedShorter);

    const auto expectedLongerNode = NodeInspected{
        .path = {{20}},
        .edges = {},
        .parent = shorterNodeId,
    };
    EXPECT_EQ(m_trie.GetNode(longerNodeId), expectedLongerNode);

    CheckFullPathToNode(m_trie, longerNodeId, LongerPath);
    CheckFullPathToNode(m_trie, shorterNodeId, ShorterPath);
}

TEST_F(StacktraceTreeTrieFixture, Append_SharedPrefix_SplitLast)
{
    const std::vector<PathKey> LeftPath{{10}, {20}};
    const std::vector<PathKey> RightPath{{10}, {30}};
    const std::vector<PathKey> CommonPrefixPath{{10}};
    const std::vector<PathKey> ExtendedLeftPath{{10}, {20}, {30}};
    const auto leftNodeId = m_trie.Append(LeftPath);
    const auto rightNodeId = m_trie.Append(RightPath);
    const auto prefixNodeId = m_trie.Append(CommonPrefixPath);
    const auto extendedLeftNodeId = m_trie.Append(ExtendedLeftPath);

    std::set<NodeId> st{leftNodeId, rightNodeId, prefixNodeId, extendedLeftNodeId};
    EXPECT_EQ(st.size(), 4); // all unique
    EXPECT_EQ(m_trie.GetNodesCount(), 5);

    const auto expectedPrefix = NodeInspected{
        .path = CommonPrefixPath,
        .edges = {{{20}, leftNodeId}, {{30}, rightNodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(prefixNodeId), expectedPrefix);

    const auto expectedLeft = NodeInspected{
        .path = {{20}},
        .edges = {{{30}, extendedLeftNodeId}},
        .parent = prefixNodeId,
    };
    EXPECT_EQ(m_trie.GetNode(leftNodeId), expectedLeft);
    EXPECT_EQ(m_trie.GetNode(extendedLeftNodeId).parent, leftNodeId);

    CheckFullPathToNode(m_trie, leftNodeId, LeftPath);
    CheckFullPathToNode(m_trie, rightNodeId, RightPath);
    CheckFullPathToNode(m_trie, prefixNodeId, CommonPrefixPath);
    CheckFullPathToNode(m_trie, extendedLeftNodeId, ExtendedLeftPath);
}

TEST_F(StacktraceTreeTrieFixture, Append_MultipleSplits_PreservesExistingIds)
{
    const std::vector<PathKey> LongestPath{{1}, {2}, {3}, {4}};
    const std::vector<PathKey> FirstSplitPath{{1}, {2}, {3}, {5}};
    const std::vector<PathKey> SecondSplitPath{{1}, {7}};
    const std::vector<PathKey> ThirdSplitPath{{1}, {2}, {6}};
    const std::vector<PathKey> TestPrefixPath{{1}, {2}};
    const std::vector<PathKey> LongTestPrefixPath{{1}, {2}, {3}};

    const auto longestNodeId = m_trie.Append(LongestPath);
    const auto firstSplitNodeId = m_trie.Append(FirstSplitPath);
    const auto secondSplitNodeId = m_trie.Append(SecondSplitPath);
    const auto thirdSplitNodeId = m_trie.Append(ThirdSplitPath);

    EXPECT_EQ(m_trie.GetNodesCount(), 8);

    CheckFullPathToNode(m_trie, longestNodeId, LongestPath);
    CheckFullPathToNode(m_trie, firstSplitNodeId, FirstSplitPath);
    CheckFullPathToNode(m_trie, secondSplitNodeId, SecondSplitPath);
    CheckFullPathToNode(m_trie, thirdSplitNodeId, ThirdSplitPath);

    const auto testPrefixNodeId = m_trie.Append(TestPrefixPath);
    CheckFullPathToNode(m_trie, testPrefixNodeId, TestPrefixPath);

    const auto longTestPrefixNodeId = m_trie.Append(LongTestPrefixPath);
    CheckFullPathToNode(m_trie, longTestPrefixNodeId, LongTestPrefixPath);

    // same number of nodes
    EXPECT_EQ(m_trie.GetNodesCount(), 8);

    const auto expectedLongTestPrefixNode = NodeInspected{
        .path = {{3}},
        .edges = {{{4}, longestNodeId}, {{5}, firstSplitNodeId}},
        .parent = testPrefixNodeId,
    };
    const auto f = m_trie.GetNode(longTestPrefixNodeId);
    EXPECT_EQ(m_trie.GetNode(longTestPrefixNodeId), expectedLongTestPrefixNode);
}

TEST_F(StacktraceTreeTrieFixture, Append_DisjointAtRoot_UsesFullPathKey)
{
    const std::vector<PathKey> LeftPath{{1}, {7}};
    const std::vector<PathKey> RightPath{{2}, {7}};
    const auto leftNodeId = m_trie.Append(LeftPath);
    const auto rightNodeId = m_trie.Append(RightPath);

    EXPECT_EQ(m_trie.GetNodesCount(), 3);
    CheckFullPathToNode(m_trie, leftNodeId, LeftPath);
    CheckFullPathToNode(m_trie, rightNodeId, RightPath);

    const auto expectedRoot = NodeInspected{
        .path = {},
        .edges = {{{1}, leftNodeId}, {{2}, rightNodeId}},
        .parent = Root,
    };
    EXPECT_EQ(m_trie.GetNode(Root), expectedRoot);
}

TEST_F(StacktraceTreeTrieFixture, Append_AtCapacity_SplitAtRootReturnsRoot)
{
    TrieInspector trie{2};
    const std::vector<PathKey> LeftPath{{10}, {20}};
    const std::vector<PathKey> RightPath{{30}};
    const auto nodeId = trie.Append(LeftPath);
    EXPECT_NE(nodeId, Root);

    // Can't add new node with path [30]
    EXPECT_EQ(trie.Append(RightPath), Root);
    EXPECT_EQ(trie.GetNodesCount(), 2);

    CheckFullPathToNode(trie, nodeId, LeftPath);
}

TEST_F(StacktraceTreeTrieFixture, Append_AtCapacity_SplitBelowRootReturnsParent)
{
    TrieInspector trie{3};
    const std::vector<PathKey> ParentPath{{10}};
    const std::vector<PathKey> LongerPath{{10}, {20}, {30}};
    const std::vector<PathKey> ShorterPath{{10}, {20}};
    const auto parentId = trie.Append(ParentPath);
    const auto longerNodeId = trie.Append(LongerPath);
    EXPECT_EQ(trie.GetNodesCount(), 3);

    EXPECT_NE(parentId, Root);
    EXPECT_NE(longerNodeId, Root);
    EXPECT_NE(longerNodeId, parentId);
    // can't split longer path to make a node for a shorter path, attribute to parent path
    EXPECT_EQ(trie.Append(ShorterPath), parentId);
    EXPECT_EQ(trie.GetNodesCount(), 3);

    CheckFullPathToNode(trie, parentId, ParentPath);
    CheckFullPathToNode(trie, longerNodeId, LongerPath);
}

TEST_F(StacktraceTreeTrieFixture, Append_OneSlotLeft_ShorterPathUsesLastNode)
{
    TrieInspector trie{3};
    const std::vector<PathKey> LongerPath{{10}, {20}};
    const std::vector<PathKey> ShorterPath{{10}};
    const std::vector<PathKey> DivergentPath{{10}, {30}};
    const auto longerNodeId = trie.Append(LongerPath);
    const auto shorterNodeId = trie.Append(ShorterPath);

    EXPECT_NE(longerNodeId, Root);
    EXPECT_NE(shorterNodeId, Root);
    EXPECT_NE(shorterNodeId, longerNodeId);
    EXPECT_EQ(trie.GetNodesCount(), 3);
    // divergent path can't be extended over shorter path because nodes capacity was exceeed
    EXPECT_EQ(trie.Append(DivergentPath), shorterNodeId);
    EXPECT_EQ(trie.GetNodesCount(), 3);

    CheckFullPathToNode(trie, longerNodeId, LongerPath);
    CheckFullPathToNode(trie, shorterNodeId, ShorterPath);
}

TEST_F(StacktraceTreeTrieFixture, GetTrace_EmptyPath_ClearsResult)
{
    std::vector<PathKey> result{{42}};
    m_trie.GetTrace(Root, result);
    EXPECT_TRUE(result.empty());
}

} // namespace memhawk::trees
