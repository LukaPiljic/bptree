//
// Created by luka-piljic on 16/12/2026.
//

// MergePolicy::OnlyWhenEmpty on 128-byte pages (leaf capacity 6, inner capacity 5): erase
// never redistributes or merges, and a node only leaves the tree once it is empty. The
// rebalancing tests (btree_rebalance_test.cpp) cover MergePolicy::Eager.

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/meta.hpp>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

#include "support/pins.hpp"
#include "tree_builder.hpp"

namespace {
using bptree::test::expect_no_pins;

using bptree::MergePolicy;
using tree_builder::free_list_length;
using tree_builder::Keys;
using tree_builder::Store;
using tree_builder::Tree;
using tree_builder::U64;

constexpr MergePolicy kLazy = MergePolicy::OnlyWhenEmpty;
using Groups = std::vector<std::vector<Keys>>;

void erase_checked(Tree& tree, U64 k) {
    EXPECT_TRUE(tree.erase(k)) << "key " << k;
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_FALSE(tree.contains(k)) << "key " << k;
}

void erase_all_checked(Tree& tree, const std::vector<U64>& keys) {
    for (const U64 k : keys) {
        erase_checked(tree, k);
    }
}

TEST(BTreeMergePolicy, DefaultIsEagerAndOpenReadsThePolicyBack) {
    Store eager_store{1};
    EXPECT_EQ(Tree::create(eager_store).merge_policy(), MergePolicy::Eager);
    EXPECT_EQ(Tree::open(eager_store).merge_policy(), MergePolicy::Eager);

    Store lazy_store{1};
    (void)Tree::create(lazy_store, kLazy);
    EXPECT_EQ(Tree::open(lazy_store).merge_policy(), kLazy);
}

// Leaves at 3, 3, 3 go down to 1 entry each: under Eager every one of these erases would
// rebalance; under OnlyWhenEmpty nothing moves and no page is freed.
TEST(BTreeOnlyWhenEmpty, SparseLeavesStay) {
    Store store{1};
    Tree tree = tree_builder::build(store, {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}}, kLazy);
    const std::size_t free_before = free_list_length(store);  // the builder's spare page
    erase_all_checked(tree, {20, 30, 50, 60, 80, 90});
    EXPECT_EQ(tree_builder::leaves_of(store, tree), (std::vector<Keys>{{10}, {40}, {70}}));
    EXPECT_EQ(tree_builder::separators_of(store, tree.root_id()), (Keys{40, 70}));
    EXPECT_EQ(free_list_length(store), free_before);
}

// The middle leaf empties: it is unlinked, freed, and removed with the separator to its
// left (40), so the left leaf's range widens to cover it.
TEST(BTreeOnlyWhenEmpty, EmptyLeafIsUnlinkedAndFreed) {
    Store store{1};
    Tree tree = tree_builder::build(store, {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}}, kLazy);
    const auto children = tree_builder::children_of(store, tree.root_id());
    erase_all_checked(tree, {40, 50, 60});
    EXPECT_EQ(tree_builder::leaves_of(store, tree),
              (std::vector<Keys>{{10, 20, 30}, {70, 80, 90}}));
    EXPECT_EQ(tree_builder::separators_of(store, tree.root_id()), (Keys{70}));
    EXPECT_EQ(tree_builder::free_list_head(store), children.at(1));

    EXPECT_TRUE(tree.insert(45, 4500));  // routed to the left leaf now
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(tree_builder::leaves_of(store, tree),
              (std::vector<Keys>{{10, 20, 30, 45}, {70, 80, 90}}));
}

// The leftmost leaf empties: child 0 goes together with keys[0].
TEST(BTreeOnlyWhenEmpty, EmptyLeftmostLeafTakesTheFirstSeparator) {
    Store store{1};
    Tree tree = tree_builder::build(store, {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}}, kLazy);
    erase_all_checked(tree, {10, 20, 30});
    EXPECT_EQ(tree_builder::leaves_of(store, tree),
              (std::vector<Keys>{{40, 50, 60}, {70, 80, 90}}));
    EXPECT_EQ(tree_builder::separators_of(store, tree.root_id()), (Keys{70}));
}

// When the inner node [40] loses one of its two leaves it is left with 0 keys and 1 child:
// valid under OnlyWhenEmpty, and inserts still route through it (child_slot on an inner
// node with count 0 returns 0).
TEST(BTreeOnlyWhenEmpty, InnerNodeWithZeroKeysStillRoutes) {
    Store store{1};
    Tree tree = tree_builder::build(
        store, Groups{{{10, 20, 30}, {40, 50, 60}}, {{70, 80, 90}, {100, 110, 120}}}, kLazy);
    const auto inners = tree_builder::children_of(store, tree.root_id());
    erase_all_checked(tree, {10, 20, 30});
    EXPECT_EQ(tree_builder::separators_of(store, inners.at(0)), Keys{});
    EXPECT_EQ(tree_builder::children_of(store, inners.at(0)).size(), 1U);

    EXPECT_TRUE(tree.insert(15, 1500));
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(tree.get(15), std::optional<U64>{1500});
}

// Both leaves under the left inner node empty: the inner node empties too and is removed
// from the root. The root then has no separator left and collapses: height 3 -> 2.
TEST(BTreeOnlyWhenEmpty, EmptyInnerNodeIsRemovedAndTheRootCollapses) {
    Store store{1};
    Tree tree = tree_builder::build(
        store, Groups{{{10, 20, 30}, {40, 50, 60}}, {{70, 80, 90}, {100, 110, 120}}}, kLazy);
    const auto inners = tree_builder::children_of(store, tree.root_id());
    erase_all_checked(tree, {10, 20, 30, 40, 50, 60});
    EXPECT_EQ(tree.height(), 2U);
    EXPECT_EQ(tree.root_id(), inners.at(1));
    EXPECT_EQ(tree_builder::leaves_of(store, tree),
              (std::vector<Keys>{{70, 80, 90}, {100, 110, 120}}));
    // 2 leaves, the left inner node and the old root, plus the builder's spare page.
    EXPECT_EQ(free_list_length(store), 5U);
}

// The collapse cascades: the right subtree is a chain of single-child inner nodes after the
// left subtree empties, so the root collapses twice in one erase, down to a leaf root.
TEST(BTreeOnlyWhenEmpty, CollapseCascadesThroughSingleChildInnerNodes) {
    Store store{1};
    Tree tree = tree_builder::build(
        store, Groups{{{10, 20, 30}, {40, 50, 60}}, {{70, 80, 90}, {100, 110, 120}}}, kLazy);
    erase_all_checked(tree, {100, 110, 120});  // right inner node: 0 keys, 1 child
    erase_all_checked(tree, {10, 20, 30, 40, 50, 60});
    EXPECT_EQ(tree.height(), 1U);
    EXPECT_EQ(tree_builder::leaves_of(store, tree), (std::vector<Keys>{{70, 80, 90}}));
    EXPECT_EQ(free_list_length(store), store.allocated_page_count() - 2);
}

// Insert 500 random keys and erase them all in another random order: every leaf empties at
// some point, and at the end only the meta page and the root leaf are not on the free list.
TEST(BTreeOnlyWhenEmpty, DrainAWholeTree) {
    std::vector<U64> keys(500);
    for (std::size_t i = 0; i < keys.size(); ++i) {
        keys.at(i) = i * 7 + 1;
    }
    std::mt19937 rng{9};  // NOLINT(cert-msc32-c,cert-msc51-cpp): fixed seed, reproducible
    std::ranges::shuffle(keys, rng);
    Store store{1};
    Tree tree = Tree::create(store, kLazy);
    for (const U64 k : keys) {
        ASSERT_TRUE(tree.insert(k, k));
    }
    ASSERT_GE(tree.height(), 3U);
    std::ranges::shuffle(keys, rng);
    erase_all_checked(tree, keys);
    EXPECT_TRUE(tree.empty());
    EXPECT_EQ(tree.height(), 1U);
    EXPECT_EQ(free_list_length(store), store.allocated_page_count() - 2);
}

TEST(BTreeMergePolicyDeathTest, OpenRejectsTheOldFormatVersion) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    (void)Tree::create(store);
    {
        auto guard = store.fix(bptree::meta_page_id(store.segment()), bptree::Mode::Write);
        bptree::as_meta(guard.writable_bytes())->format_version = 1;  // before the policy field
    }
    EXPECT_DEATH((void)Tree::open(store), "unknown format version");
#endif
}

// The minimum fill validate() checks comes from the meta page: the same tree that is valid
// under OnlyWhenEmpty (leaves with 1 entry) fails under Eager's minimum of 3.
TEST(BTreeMergePolicyDeathTest, ValidateChecksTheMinimumOfTheStoredPolicy) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    Tree tree = tree_builder::build(store, {{10, 20, 30}, {40, 50, 60}}, kLazy);
    erase_all_checked(tree, {20, 30});
    {
        auto guard = store.fix(bptree::meta_page_id(store.segment()), bptree::Mode::Write);
        bptree::as_meta(guard.writable_bytes())->merge_policy = MergePolicy::Eager;
    }
    EXPECT_DEATH(tree.validate(), "below its minimum fill");
#endif
}

}  // namespace
