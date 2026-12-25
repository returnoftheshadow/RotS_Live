#include "rots/intrusive_lists/each.h"
#include "rots/intrusive_lists/intrusive_list.h"
#include <gtest/gtest.h>

namespace {
// A node that can sit in a plain next chain and in a hooked list.
struct Node {
    Node* next = nullptr; // Following node for each() and each_removable().
    rots::intrusive_lists::Hook<Node> link; // Membership in the IntrusiveList under test.
};
} // namespace

TEST(IntrusiveLists, RejectsDuplicateAndForeignMembershipAndDetachesOnDestruction)
{
    Node first;
    Node middle;
    Node last;
    using List = rots::intrusive_lists::IntrusiveList<Node, &Node::link>;
    List other;
    {
        List list;
        ASSERT_TRUE(list.push_back(first));
        EXPECT_FALSE(other.push_back(first));
        EXPECT_FALSE(list.push_back(first));
        ASSERT_TRUE(list.push_back(middle));
        ASSERT_TRUE(list.push_back(last));
        EXPECT_FALSE(other.erase(middle));
        EXPECT_TRUE(list.erase(middle));
        EXPECT_EQ(&last, first.link.successor());
        EXPECT_EQ(&first, last.link.predecessor());
        EXPECT_EQ(&last, list.back());
        EXPECT_TRUE(list.erase(first));
        EXPECT_EQ(&last, list.front());
        EXPECT_EQ(nullptr, last.link.predecessor());
    }
    EXPECT_TRUE(other.push_back(last));
    EXPECT_TRUE(other.erase(last));
    EXPECT_EQ(nullptr, other.back());
    EXPECT_EQ(nullptr, other.front());
}

TEST(IntrusiveLists, OnlyLiveWalkFollowsAnInsertionAfterTheCurrentNode)
{
    Node first;
    Node inserted;
    Node last;
    first.next = &last;
    inserted.next = &last;
    intrusive::list_view<&Node::next> live = intrusive::each<&Node::next>(&first);
    intrusive::list_range<intrusive::removable_iterator<&Node::next>> removable = intrusive::each_removable<&Node::next>(&first);
    auto current = live.begin();
    auto saved = removable.begin();
    first.next = &inserted;
    ++current;
    ++saved;
    EXPECT_EQ(&inserted, current.operator->());
    EXPECT_EQ(&last, saved.operator->());
}
