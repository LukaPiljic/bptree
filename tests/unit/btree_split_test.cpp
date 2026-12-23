//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <numeric>
#include <optional>
#include <random>
#include <vector>

#include "support/pins.hpp"

namespace {
using bptree::test::expect_no_pins;

using bptree::Mode;
using bptree::PageId;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
static_assert(Tree::Leaf::kCapacity == 6 && Tree::Inner::kCapacity == 5);

// Inserts k (value k * 100) and validates the whole tree, so a split that breaks an
// invariant fails on the insert that broke it.
void insert_checked(Tree& tree, U64 k) {
    EXPECT_TRUE(tree.insert(k, k * 100)) << "key " << k;
    tree.validate();
    expect_no_pins(tree.store());
}

// Every inserted key is found with its value; a few keys that were never inserted are not.
void expect_all_found(const Tree& tree, const std::vector<U64>& inserted) {
    EXPECT_EQ(tree.size(), inserted.size());
    for (const U64 k : inserted) {
        EXPECT_EQ(tree.get(k), std::optional<U64>{k * 100}) << "key " << k;
        EXPECT_FALSE(tree.contains(k + 1)) << "key " << k + 1;  // keys are multiples of 10
    }
}

std::vector<U64> leaf_keys(Store& store, PageId leaf_id) {
    const auto guard = store.fix(leaf_id, Mode::Read);
    const Tree::Leaf* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
    return {leaf->keys.begin(), leaf->keys.begin() + leaf->header.count};
}

// The root after the first split: one separator, two leaf children.
struct RootView {
    std::vector<U64> separators;
    std::vector<PageId> children;
};

RootView root_view(Store& store, const Tree& tree) {
    const auto guard = store.fix(tree.root_id(), Mode::Read);
    const Tree::Inner* root = bptree::as_inner<U64>(guard.bytes());
    const std::size_t n = root->header.count;
    return {{root->keys.begin(), root->keys.begin() + static_cast<std::ptrdiff_t>(n)},
            {root->children.begin(), root->children.begin() + static_cast<std::ptrdiff_t>(n) + 1}};
}

// Inserts 10, 20, ..., 70 in `order`; the 7th insert overflows the root leaf. Whatever
// the order, the overflow buffer is 10..70 and splits 4 + 3 with separator 50.
void expect_first_root_split(const std::vector<U64>& order) {
    Store store{1};
    Tree tree = Tree::create(store);
    for (std::size_t i = 0; i + 1 < order.size(); ++i) {
        insert_checked(tree, order.at(i));
    }
    EXPECT_EQ(tree.height(), 1U);

    insert_checked(tree, order.back());
    EXPECT_EQ(tree.height(), 2U);
    const RootView root = root_view(store, tree);
    ASSERT_EQ(root.separators, (std::vector<U64>{50}));
    EXPECT_EQ(leaf_keys(store, root.children.at(0)), (std::vector<U64>{10, 20, 30, 40}));
    EXPECT_EQ(leaf_keys(store, root.children.at(1)), (std::vector<U64>{50, 60, 70}));
    expect_all_found(tree, order);
}

TEST(BTreeLeafSplit, SeventhAscendingKeySplitsTheRootLeaf) {
    expect_first_root_split({10, 20, 30, 40, 50, 60, 70});
}

TEST(BTreeLeafSplit, SeventhDescendingKeySplitsTheRootLeaf) {
    expect_first_root_split({70, 60, 50, 40, 30, 20, 10});
}

TEST(BTreeLeafSplit, SeventhKeyInTheMiddleSplitsTheRootLeaf) {
    expect_first_root_split({10, 20, 30, 50, 60, 70, 40});
}

// Walks the leaf chain forward from the leftmost leaf and checks it against the root's
// children, left to right, and every prev link against the leaf before it.
void expect_leaf_chain(Store& store, const Tree& tree) {
    const RootView root = root_view(store, tree);
    PageId prev = PageId::invalid();
    PageId current = root.children.front();
    std::size_t visited = 0;
    while (current.valid()) {
        ASSERT_LT(visited, root.children.size()) << "leaf chain is longer than the tree";
        EXPECT_EQ(current, root.children.at(visited)) << "leaf " << visited;
        const auto guard = store.fix(current, Mode::Read);
        const Tree::Leaf* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
        EXPECT_EQ(leaf->header.prev_leaf, prev) << "leaf " << visited;
        prev = current;
        current = leaf->header.next_leaf;
        ++visited;
    }
    EXPECT_EQ(visited, root.children.size());
}

// Ascending keys: every split happens in the rightmost leaf and leaves it with 3 keys, so
// every 4th key adds a leaf. After 23 keys there are 6 leaves (the root is full); 24..26
// fill the rightmost leaf to 6, and the 27th would split it.
TEST(BTreeLeafSplit, AscendingUntilTheRootIsFull) {
    Store store{1};
    Tree tree = Tree::create(store);
    std::vector<U64> inserted;
    for (U64 k = 10; k <= 260; k += 10) {
        insert_checked(tree, k);
        inserted.push_back(k);
    }
    EXPECT_EQ(tree.height(), 2U);
    EXPECT_EQ(root_view(store, tree).children.size(), Tree::Inner::kCapacity + 1);
    expect_leaf_chain(store, tree);
    expect_all_found(tree, inserted);
}

// Descending keys: every split happens in the leftmost leaf and leaves it with 4 keys, so
// every 3rd key adds a leaf. After 21 keys there are 6 leaves and the leftmost holds 6.
TEST(BTreeLeafSplit, DescendingUntilTheRootIsFull) {
    Store store{1};
    Tree tree = Tree::create(store);
    std::vector<U64> inserted;
    for (U64 k = 210; k >= 10; k -= 10) {
        insert_checked(tree, k);
        inserted.push_back(k);
    }
    EXPECT_EQ(tree.height(), 2U);
    EXPECT_EQ(root_view(store, tree).children.size(), Tree::Inner::kCapacity + 1);
    expect_leaf_chain(store, tree);
    expect_all_found(tree, inserted);
}

// Random orders. Non-root leaves never drop below 3 keys without deletes, so 15 keys fit in
// at most 5 leaves: the root inner node can never overflow here.
TEST(BTreeLeafSplit, ShuffledOrders) {
    std::vector<U64> keys(15);
    std::iota(keys.begin(), keys.end(), U64{1});
    std::ranges::transform(keys, keys.begin(), [](U64 k) { return k * 10; });
    std::mt19937 rng{7};  // NOLINT(cert-msc32-c,cert-msc51-cpp): fixed seed, reproducible
    for (int round = 0; round < 50; ++round) {
        std::ranges::shuffle(keys, rng);
        Store store{1};
        Tree tree = Tree::create(store);
        for (const U64 k : keys) {
            insert_checked(tree, k);
        }
        expect_leaf_chain(store, tree);
        expect_all_found(tree, keys);
    }
}

}  // namespace