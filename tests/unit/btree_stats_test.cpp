//
// Created by luka-piljic on 16/12/2026.
//

// stats(): node counts and fill per level, free pages, bytes per key. Checked against shapes
// drawn by hand (docs/img/tree-20-asc.svg) and against the independent census walk the erase
// tests use (support/page_census.hpp).

#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/stats.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <random>
#include <sstream>
#include <string>

#include "support/page_census.hpp"
#include "support/pins.hpp"

namespace {

using bptree::TreeStats;
using bptree::test::expect_no_pins;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6, inner capacity 5
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
static_assert(Tree::Leaf::kCapacity == 6 && Tree::Inner::kCapacity == 5);

void insert_ascending(Tree& tree, U64 n) {
    for (U64 k = 1; k <= n; ++k) {
        EXPECT_TRUE(tree.insert(k, k));
    }
}

void expect_level(const TreeStats& s, std::size_t level, U64 nodes, U64 entries) {
    ASSERT_LT(level, s.levels.size());
    EXPECT_EQ(s.levels.at(level).nodes, nodes) << "level " << level;
    EXPECT_EQ(s.levels.at(level).entries, entries) << "level " << level;
}

TEST(BTreeStats, EmptyTree) {
    Store store{1};
    const Tree tree = Tree::create(store);
    const TreeStats s = tree.stats();
    EXPECT_EQ(s.height, 1U);
    EXPECT_EQ(s.size, 0U);
    EXPECT_EQ(s.levels.size(), 1U);
    expect_level(s, 0, 1, 0);
    EXPECT_EQ(s.leaf_count + s.inner_count + s.free_pages, 1U);
    EXPECT_EQ(s.bytes_used, 2U * 128U);  // the meta page and the root leaf
    EXPECT_EQ(s.bytes_per_key, 0.0);
    expect_no_pins(store);
}

TEST(BTreeStats, SingleLeaf) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_ascending(tree, 3);
    const TreeStats s = tree.stats();
    EXPECT_EQ(s.height, 1U);
    expect_level(s, 0, 1, 3);
    EXPECT_DOUBLE_EQ(s.levels.at(0).avg_fill, 0.5);
    EXPECT_DOUBLE_EQ(s.levels.at(0).min_fill, 0.5);
    EXPECT_DOUBLE_EQ(s.bytes_per_key, 2.0 * 128.0 / 3.0);
}

// Keys 1 to 20 in ascending order, the tree drawn in the README (docs/img/tree-20-asc.svg, there
// with keys 10, 20, ..., 200): every leaf split at the right edge leaves 4 entries behind, so five
// leaves of 4, under one root with 4 separators.
TEST(BTreeStats, TwentyAscendingKeysMatchTheDrawing) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_ascending(tree, 20);
    const TreeStats s = tree.stats();
    EXPECT_EQ(s.height, 2U);
    expect_level(s, 0, 5, 20);
    expect_level(s, 1, 1, 4);
    EXPECT_DOUBLE_EQ(s.leaf_fill(), 4.0 / 6.0);
    EXPECT_DOUBLE_EQ(s.levels.at(0).min_fill, 4.0 / 6.0);
    EXPECT_EQ(s.bytes_used, (1U + 5U + 1U) * 128U);
    expect_no_pins(store);
}

// Grow, then erase most keys: stats() agrees with size(), with the sum of the leaves, and with
// the census walk on every count, under both merge policies.
class BTreeStatsShrink : public ::testing::TestWithParam<bptree::MergePolicy> {};

void grow_then_shrink(Tree& tree) {
    std::mt19937_64 rng{3};
    for (U64 i = 0; i < 3000; ++i) {
        (void)tree.insert(rng() % 5000, i);
    }
    for (U64 i = 0; i < 6000; ++i) {
        (void)tree.erase(rng() % 5000);
    }
    tree.validate();
}

TEST_P(BTreeStatsShrink, AgreesWithTheCensusAfterAnEraseHeavySequence) {
    Store store{1};
    Tree tree = Tree::create(store, GetParam());
    grow_then_shrink(tree);
    const TreeStats s = tree.stats();
    const bptree::test::Census census = bptree::test::take_census(store, tree);
    EXPECT_EQ(s.size, tree.size());
    EXPECT_EQ(s.levels.at(0).entries, tree.size());
    EXPECT_EQ(s.height, census.height);
    EXPECT_EQ(s.leaf_count + s.inner_count, census.tree_pages());
    EXPECT_EQ(s.free_pages, census.free_pages);
    EXPECT_GT(s.free_pages, 0U);
    EXPECT_EQ(s.bytes_used / 128U, store.allocated_page_count());  // every page is accounted
    EXPECT_DOUBLE_EQ(s.leaf_fill(), census.avg_leaf_fill);
    expect_no_pins(store);
}

INSTANTIATE_TEST_SUITE_P(Policies, BTreeStatsShrink,
                         ::testing::Values(bptree::MergePolicy::Eager,
                                           bptree::MergePolicy::OnlyWhenEmpty),
                         [](const ::testing::TestParamInfo<bptree::MergePolicy>& param_info) {
                             return param_info.param == bptree::MergePolicy::Eager
                                        ? "Eager"
                                        : "OnlyWhenEmpty";
                         });

TEST(BTreeStats, PrintsOneLinePerLevel) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_ascending(tree, 20);
    std::ostringstream out;
    out << tree.stats();
    const std::string text = out.str();
    EXPECT_NE(text.find("height 2, 20 keys, 5 leaves, 1 inner"), std::string::npos) << text;
    EXPECT_NE(text.find("level 1: 1 nodes, 4 entries"), std::string::npos) << text;
    EXPECT_NE(text.find("level 0 (leaves): 5 nodes, 20 entries, fill avg 66.7%"), std::string::npos)
        << text;
}

}  // namespace
