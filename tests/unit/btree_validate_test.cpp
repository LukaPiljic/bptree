//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <utility>

#include "hand_built_tree.hpp"
#include "support/pins.hpp"

namespace {
using bptree::test::expect_no_pins;

using bptree::Mode;
using hand_built::Leaf;
using hand_built::Store;
using hand_built::Tree;
using hand_built::U64;

// The minimums on 128-byte pages, from the node capacities.
static_assert(Leaf::kCapacity == 6 && Leaf::kMinFill == 3);
static_assert(Tree::Inner::kCapacity == 5 && Tree::Inner::kMinFill == 2);  // 3 children
static_assert(Leaf::kMinRootFill == 0 && Tree::Inner::kMinRootFill == 1);

TEST(BTreeValidate, NewTreeIsValid) {
    Store store{1};
    const Tree tree = Tree::create(store);
    tree.validate();
    expect_no_pins(tree.store());
}

TEST(BTreeValidate, FullSingleLeafIsValid) {
    Store store{1};
    Tree tree = Tree::create(store);
    for (U64 k = 1; k <= Leaf::kCapacity; ++k) {
        EXPECT_TRUE(tree.insert(k, k * 100));
    }
    tree.validate();
    expect_no_pins(tree.store());
}

TEST(BTreeValidate, HandBuiltTreeIsValid) {
    Store store{1};
    (void)hand_built::build(store);
    Tree::open(store).validate();
    expect_no_pins(store);
}

// Each death test breaks exactly one invariant of the valid hand-built tree.

// Fixes one leaf of the hand-built tree for writing and lets `edit` break it.
template <typename Edit>
void break_leaf(Store& store, bptree::PageId leaf_id, Edit edit) {
    auto guard = store.fix(leaf_id, Mode::Write);
    edit(*bptree::as_leaf<U64, U64>(guard.writable_bytes()));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest death-test macro expansion
TEST(BTreeValidateDeathTest, KeysOutOfOrder) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const auto pages = hand_built::build(store);
    break_leaf(store, pages.a, [](Leaf& a) { std::swap(a.keys.at(1), a.keys.at(2)); });
    EXPECT_DEATH(Tree::open(store).validate(), "page 1: keys are not strictly increasing");
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest death-test macro expansion
TEST(BTreeValidateDeathTest, KeyOutsideSeparatorBounds) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const auto pages = hand_built::build(store);
    // Leaf A sits left of separator 40, so 45 belongs in leaf B. The keys stay sorted.
    break_leaf(store, pages.a, [](Leaf& a) { a.keys.at(2) = 45; });
    EXPECT_DEATH(Tree::open(store).validate(), "key not below its subtree's upper bound");
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest death-test macro expansion
TEST(BTreeValidateDeathTest, LeafAtWrongLevel) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const auto pages = hand_built::build(store);
    break_leaf(store, pages.b, [](Leaf& b) { b.header.level = 1; });
    EXPECT_DEATH(Tree::open(store).validate(), "level is not exactly one below the parent's");
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest death-test macro expansion
TEST(BTreeValidateDeathTest, BrokenPrevLeaf) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const auto pages = hand_built::build(store);
    break_leaf(store, pages.c, [&](Leaf& c) { c.header.prev_leaf = pages.a; });
    EXPECT_DEATH(Tree::open(store).validate(), "prev_leaf is not the left neighbour");
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest death-test macro expansion
TEST(BTreeValidateDeathTest, WrongSizeInMetaPage) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    (void)hand_built::build(store);
    {
        auto guard = store.fix(bptree::meta_page_id(1), Mode::Write);
        bptree::as_meta(guard.writable_bytes())->size = 8;  // the leaves hold 9 keys
    }
    EXPECT_DEATH(Tree::open(store).validate(), "size in the meta page differs");
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest death-test macro expansion
TEST(BTreeValidateDeathTest, LeafBelowMinimumFill) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const auto pages = hand_built::build(store);
    break_leaf(store, pages.b, [](Leaf& b) { b.header.count = 2; });
    EXPECT_DEATH(Tree::open(store).validate(), "below its minimum fill");
#endif
}

}  // namespace