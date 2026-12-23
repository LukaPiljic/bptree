//
// Created by luka-piljic on 16/12/2026.
//

// SplitPolicy::RightmostAppend: an append to the rightmost leaf splits 90/10 instead of
// 50/50, so ascending inserts fill the leaves. Every other split stays 50/50, the policy is
// stored in the meta page, and validate() lets the rightmost leaf be underfull.

#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <vector>

#include "support/pins.hpp"
#include "support/tree_walk.hpp"

namespace {

using bptree::MergePolicy;
using bptree::SplitPolicy;
using bptree::test::expect_no_pins;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
static_assert(Tree::Leaf::kCapacity == 6);

// The entry count of every leaf, left to right.
std::vector<std::size_t> leaf_counts(Store& store, const Tree& tree) {
    std::vector<std::size_t> counts;
    for (bptree::PageId id = bptree::test::leftmost_leaf(store, tree); id.valid();) {
        const auto guard = store.fix(id, bptree::Mode::Read);
        const auto* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
        counts.push_back(leaf->header.count);
        id = leaf->header.next_leaf;
    }
    return counts;
}

void insert_keys(Tree& tree, const std::vector<U64>& keys) {
    for (const U64 k : keys) {
        EXPECT_TRUE(tree.insert(k, k * 10)) << k;
    }
}

std::vector<U64> ascending(U64 n) {
    std::vector<U64> keys;
    for (U64 k = 1; k <= n; ++k) {
        keys.push_back(k);
    }
    return keys;
}

TEST(BTreeSplitPolicy, DefaultIsHalfAndOpenReadsThePolicyBack) {
    Store half_store{1};
    EXPECT_EQ(Tree::create(half_store).split_policy(), SplitPolicy::Half);
    EXPECT_EQ(Tree::open(half_store).split_policy(), SplitPolicy::Half);

    Store append_store{1};
    (void)Tree::create(append_store, MergePolicy::Eager, SplitPolicy::RightmostAppend);
    EXPECT_EQ(Tree::open(append_store).split_policy(), SplitPolicy::RightmostAppend);
    EXPECT_EQ(Tree::open(append_store).merge_policy(), MergePolicy::Eager);
}

// Ascending 1..20 in leaves of 6: Half leaves 4 + 4 + 4 + 4 + 4 (docs/img/tree-20-asc.svg),
// RightmostAppend keeps all 6 on the left at every split (90% of 7, at most the capacity).
TEST(BTreeSplitPolicy, AscendingAppendsFillTheLeaves) {
    Store half_store{1};
    Tree half = Tree::create(half_store, MergePolicy::Eager, SplitPolicy::Half);
    insert_keys(half, ascending(20));
    EXPECT_EQ(leaf_counts(half_store, half), (std::vector<std::size_t>{4, 4, 4, 4, 4}));

    Store store{1};
    Tree tree = Tree::create(store, MergePolicy::Eager, SplitPolicy::RightmostAppend);
    insert_keys(tree, ascending(20));
    EXPECT_EQ(leaf_counts(store, tree), (std::vector<std::size_t>{6, 6, 6, 2}));
    tree.validate();  // the rightmost leaf holds 2 < kMinFill = 3, and that is allowed
    expect_no_pins(store);
}

// A key that lands inside the rightmost leaf (not past its last key) is no append: 50/50.
TEST(BTreeSplitPolicy, InsertIntoTheMiddleOfTheRightmostLeafSplitsHalf) {
    Store store{1};
    Tree tree = Tree::create(store, MergePolicy::Eager, SplitPolicy::RightmostAppend);
    insert_keys(tree, {10, 20, 30, 40, 50, 60, 35});
    EXPECT_EQ(leaf_counts(store, tree), (std::vector<std::size_t>{4, 3}));
    tree.validate();
}

// Descending inserts hit the LEFT edge, which the policy does not touch: still 50%.
TEST(BTreeSplitPolicy, DescendingIsNotHelped) {
    Store store{1};
    Tree tree = Tree::create(store, MergePolicy::Eager, SplitPolicy::RightmostAppend);
    std::vector<U64> keys = ascending(60);
    std::ranges::reverse(keys);
    insert_keys(tree, keys);
    const auto stats = tree.stats();
    EXPECT_LT(stats.leaf_fill(), 0.7);
    tree.validate();
}

// Uneven splits, then random erases with merges: the rightmost leaf is rebalanced like any
// leaf below the minimum, and every answer stays right.
class BTreeSplitPolicyErase : public ::testing::TestWithParam<MergePolicy> {};

TEST_P(BTreeSplitPolicyErase, EraseAfterUnevenSplits) {
    Store store{1};
    Tree tree = Tree::create(store, GetParam(), SplitPolicy::RightmostAppend);
    std::map<U64, U64> map;
    std::mt19937_64 rng{11};
    for (U64 k = 0; k < 600; ++k) {
        ASSERT_TRUE(tree.insert(k, k));
        map.emplace(k, k);
        if (rng() % 3 == 0) {  // erases at random points, the tail included
            const U64 victim = rng() % (k + 1);
            EXPECT_EQ(tree.erase(victim), map.erase(victim) == 1);
        }
        if (k % 50 == 0) {
            tree.validate();
        }
    }
    tree.validate();
    EXPECT_EQ(bptree::test::collect_entries(store, tree),
              (std::vector<std::pair<U64, U64>>(map.begin(), map.end())));
    expect_no_pins(store);
}

INSTANTIATE_TEST_SUITE_P(Policies, BTreeSplitPolicyErase,
                         ::testing::Values(MergePolicy::Eager, MergePolicy::OnlyWhenEmpty),
                         [](const ::testing::TestParamInfo<MergePolicy>& param_info) {
                             return param_info.param == MergePolicy::Eager ? "Eager"
                                                                           : "OnlyWhenEmpty";
                         });

// A corrupt policy byte is caught when the tree is opened. Written as a raw byte: no
// SplitPolicy value has it.
// Only the death test below uses it, and release builds skip that test.
[[maybe_unused]] void corrupt_split_policy(Store& store, std::uint8_t value) {
    auto guard = store.fix(bptree::meta_page_id(store.segment()), bptree::Mode::Write);
    guard.writable_bytes()[offsetof(bptree::MetaNode, split_policy)] = std::byte{value};
}

TEST(BTreeSplitPolicyDeathTest, OpenRejectsAnUnknownSplitPolicy) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    (void)Tree::create(store);
    corrupt_split_policy(store, 7);
    EXPECT_DEATH((void)Tree::open(store), "unknown split policy");
#endif
}

}  // namespace
