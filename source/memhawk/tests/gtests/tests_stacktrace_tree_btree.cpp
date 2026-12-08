#include "impl/trees/stacktrace_tree_btree.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

using namespace testing;

namespace memhawk::trees
{
namespace
{
using NodeId = BtreeStacktraceTree::NodeId;
using PtrId = BtreeStacktraceTree::PtrId;

struct NewNode
{
    uintptr_t ip{};
    PtrId ptrId;
    NodeId parent;

    auto operator<=>(const NewNode&) const = default;
};

Stacktrace MakeStacktrace(const std::vector<uintptr_t>& frames)
{
    if (frames.empty())
    {
        return {};
    }
    return {reinterpret_cast<void* const*>(frames.data()), frames.size()};
}

class NodesRecorder
{
public:
    auto Callback()
    {
        return [this](uintptr_t ip, PtrId ptrId, NodeId parent) {
            m_nodes.push_back(NewNode{
                .ip = ip,
                .ptrId = ptrId,
                .parent = parent,
            });
        };
    }

    const std::vector<NewNode>& Nodes() const
    {
        return m_nodes;
    }

private:
    std::vector<NewNode> m_nodes;
};

class StacktraceTreeBtreeFixture : public Test
{
public:
    NodeId Index(const std::vector<uintptr_t>& frames, NodesRecorder& recorder)
    {
        return m_tree.index(MakeStacktrace(frames), recorder.Callback());
    }

protected:
    static constexpr NodeId Root{0};
    BtreeStacktraceTree m_tree;
};

} // namespace

TEST_F(StacktraceTreeBtreeFixture, Index_EmptyStacktrace_ExpectRootWithoutNodes)
{
    NodesRecorder recorder;

    EXPECT_EQ(m_tree.index(Stacktrace{}, recorder.Callback()), Root);
    EXPECT_TRUE(recorder.Nodes().empty());
    EXPECT_EQ(m_tree.GetEdgesCount(), 0);
    EXPECT_EQ(m_tree.GetPtrMapSize(), 0);
}

TEST_F(StacktraceTreeBtreeFixture, Index_NewStacktraceWithNullFrames_ExpectNullFramesSkipped)
{
    NodesRecorder recorder;

    EXPECT_EQ(Index({0, 30, 0, 20, 10, 0}, recorder), NodeId{3});

    std::vector<NewNode> expected{
        {10, m_tree.GetPtrId(10), Root},
        {20, m_tree.GetPtrId(20), NodeId{1}},
        {30, m_tree.GetPtrId(30), NodeId{2}},
    };
    EXPECT_THAT(recorder.Nodes(), ElementsAreArray(expected));
    EXPECT_EQ(m_tree.GetEdgesCount(), 3);
    EXPECT_EQ(m_tree.GetPtrMapSize(), 3);
}

TEST_F(StacktraceTreeBtreeFixture, Index_AllNullFrames_ExpectRootWithoutNodes)
{
    NodesRecorder recorder;

    EXPECT_EQ(Index({0, 0, 0}, recorder), Root);
    EXPECT_TRUE(recorder.Nodes().empty());
    EXPECT_EQ(m_tree.GetEdgesCount(), 0);
    EXPECT_EQ(m_tree.GetPtrMapSize(), 0);
}

TEST_F(StacktraceTreeBtreeFixture, Index_SameStacktraceTwice_ExpectOneInstance)
{
    const std::vector<uintptr_t> TestPath = {30, 20, 10};

    NodesRecorder recorder;
    const NodeId nodeId = Index(TestPath, recorder);
    const auto nodes = recorder.Nodes();

    EXPECT_EQ(Index(TestPath, recorder), nodeId);
    EXPECT_THAT(recorder.Nodes(), ElementsAreArray(nodes));
    EXPECT_EQ(m_tree.GetEdgesCount(), 3);
    EXPECT_EQ(m_tree.GetPtrMapSize(), 3);
}

TEST_F(StacktraceTreeBtreeFixture, Index_SharedPrefix_ExpectCallbacksForNewFramesOnly)
{
    const std::vector<uintptr_t> LeftPath = {10, 20, 30};
    const std::vector<uintptr_t> RightPath = {40, 20, 30};

    NodesRecorder recorder;
    const auto leftNodeId = Index(LeftPath, recorder);
    const size_t sharedNodes = recorder.Nodes().size();

    const auto rightNodeId = Index(RightPath, recorder);
    EXPECT_EQ(leftNodeId, NodeId{3});
    EXPECT_EQ(rightNodeId, NodeId{4});

    std::vector<NewNode> expected{
        {40, m_tree.GetPtrId(40), NodeId{2}},
    };

    EXPECT_EQ(recorder.Nodes().size(), sharedNodes + 1);
    EXPECT_THAT(std::span{recorder.Nodes()}.last(1), ElementsAreArray(expected));
    EXPECT_EQ(m_tree.GetEdgesCount(), 4);
    EXPECT_EQ(m_tree.GetPtrMapSize(), 4);
}

TEST_F(StacktraceTreeBtreeFixture, Index_ShorterAfterLonger_ExpectExistingNode)
{
    const std::vector<uintptr_t> LongerPath = {10, 20, 30};
    const std::vector<uintptr_t> ShorterPath = {20, 30};

    NodesRecorder recorder;
    EXPECT_EQ(Index(LongerPath, recorder), NodeId{3});
    const auto nodes = recorder.Nodes();

    EXPECT_EQ(Index(ShorterPath, recorder), NodeId{2});
    EXPECT_EQ(recorder.Nodes(), nodes);
}

TEST_F(StacktraceTreeBtreeFixture, Index_LongerAfterShorter_ExpectExtension)
{
    const std::vector<uintptr_t> LongerPath = {10, 20, 30};
    const std::vector<uintptr_t> ShorterPath = {20, 30};

    NodesRecorder recorder;
    EXPECT_EQ(Index(ShorterPath, recorder), NodeId{2});
    const auto nodes = recorder.Nodes();

    EXPECT_EQ(Index(LongerPath, recorder), NodeId{3});
    EXPECT_EQ(recorder.Nodes().size(), nodes.size() + 1);

    std::vector<NewNode> expected{
        {10, m_tree.GetPtrId(10), NodeId{2}},
    };
    EXPECT_THAT(std::span{recorder.Nodes()}.last(1), ElementsAreArray(expected));
}

TEST_F(StacktraceTreeBtreeFixture, Index_ReversedFrames_ExpectDifferentNodes)
{
    const std::vector<uintptr_t> FirstPath = {10, 20};
    const std::vector<uintptr_t> SecondPath = {20, 10};
    NodesRecorder recorder;
    const NodeId firstNodeId = Index(FirstPath, recorder);
    EXPECT_EQ(firstNodeId, NodeId{2});
    const NodeId secondNodeId = Index(SecondPath, recorder);
    EXPECT_EQ(secondNodeId, NodeId{4});

    EXPECT_EQ(m_tree.GetEdgesCount(), 4);
    EXPECT_EQ(m_tree.GetPtrMapSize(), 2);
}

} // namespace memhawk::trees
