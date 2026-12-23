//
// Created by luka-piljic on 16/12/2026.
//

// Rebalancing after erase on 128-byte pages: leaf capacity 6, minimum 3 (underflow at 2);
// inner capacity 5 keys, minimum 2 (underflow at 1). Every test starts from a tree of an
// exact shape (tree_builder.hpp) and validates after every erase.

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/node_view.hpp>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <random>
#include <vector>

#include "support/pins.hpp"
#include "tree_builder.hpp"

namespace {
using bptree::test::expect_no_pins;

using tree_builder::free_list_length;
using tree_builder::Keys;
using tree_builder::Store;
using tree_builder::Tree;
using tree_builder::U64;
static_assert(Tree::Leaf::kMinFill == 3 && Tree::Inner::kMinFill == 2);

void erase_checked(Tree& tree, U64 k) {
    EXPECT_TRUE(tree.erase(k)) << "key " << k;
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_FALSE(tree.contains(k)) << "key " << k;
}

// Every key still in the tree is found with its value (values move with their keys).
void expect_all_found(const Tree& tree, const std::vector<Keys>& leaves) {
    for (const Keys& leaf : leaves) {
        for (const U64 k : leaf) {
            EXPECT_EQ(tree.get(k), std::optional<U64>{tree_builder::value_of(k)}) << "key " << k;
        }
    }
}

// Erases `k` from a height-2 tree built from `before` and checks the leaves and the root's
// separators afterwards.
void expect_after_erase(const std::vector<Keys>& before, U64 k, const std::vector<Keys>& after,
                        const Keys& separators) {
    Store store{1};
    Tree tree = tree_builder::build(store, before);
    tree.validate();
    expect_no_pins(tree.store());
    erase_checked(tree, k);
    const std::vector<Keys> leaves = tree_builder::leaves_of(store, tree);
    EXPECT_EQ(leaves, after);
    EXPECT_EQ(tree_builder::separators_of(store, tree.root_id()), separators);
    expect_all_found(tree, leaves);
}

// ---- leaf redistribution ----------------------------------------------------------------

// The right leaf drops to 2; its left sibling has 4 > 3, so the pair evens out: 6 entries,
// 3 left and 3 right. The new separator is the right leaf's new first key.
TEST(BTreeLeafRedistribute, BorrowsFromALeftSiblingWithFour) {
    expect_after_erase({{10, 20, 30, 40}, {50, 60, 70}}, 60, {{10, 20, 30}, {40, 50, 70}}, {40});
}

TEST(BTreeLeafRedistribute, BorrowsFromALeftSiblingWithFive) {
    expect_after_erase({{10, 20, 30, 40, 45}, {50, 60, 70}}, 60, {{10, 20, 30}, {40, 45, 50, 70}},
                       {40});
}

// 2 + 6 = 8 entries: 4 and 4. Borrowing exactly one would leave 5 and 3, and the right leaf
// would underflow again on its next erase.
TEST(BTreeLeafRedistribute, BorrowsFromAFullLeftSiblingEvenly) {
    expect_after_erase({{10, 15, 20, 25, 30, 40}, {50, 60, 70}}, 60,
                       {{10, 15, 20, 25}, {30, 40, 50, 70}}, {30});
}

// The leftmost leaf has no left sibling: it borrows from the right one.
TEST(BTreeLeafRedistribute, LeftmostLeafBorrowsFromTheRight) {
    expect_after_erase({{10, 20, 30}, {40, 50, 60, 70}}, 10, {{20, 30, 40}, {50, 60, 70}}, {50});
}

// The left sibling is at the minimum and can't lend; the right one can. The left leaf and
// the separator to its right stay untouched.
TEST(BTreeLeafRedistribute, LeftAtTheMinimumSoTheRightLends) {
    expect_after_erase({{10, 20, 30}, {40, 50, 60}, {70, 80, 90, 95}}, 50,
                       {{10, 20, 30}, {40, 60, 70}, {80, 90, 95}}, {40, 80});
}

// Erasing the first key of the underflowing leaf makes the separator 50 stale for a moment;
// redistribution with the left sibling then overwrites it with the new first key, 40.
TEST(BTreeLeafRedistribute, ErasingTheFirstKeyOfTheUnderflowingLeaf) {
    expect_after_erase({{10, 20, 30, 40}, {50, 60, 70}}, 50, {{10, 20, 30}, {40, 60, 70}}, {40});
}

// ---- leaf merge ------------------------------------------------------------------------

// Leaves at 3, 3, 3: the middle one drops to 2 and no sibling can lend. It merges into its
// left sibling (2 + 3 = 5 entries), the separator 40 and the middle page leave the root,
// and the middle page becomes the head of the free list.
TEST(BTreeLeafMerge, MergesIntoTheLeftSibling) {
    Store store{1};
    Tree tree = tree_builder::build(store, {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}});
    const auto children = tree_builder::children_of(store, tree.root_id());
    erase_checked(tree, 50);
    EXPECT_EQ(tree_builder::leaves_of(store, tree),
              (std::vector<Keys>{{10, 20, 30, 40, 60}, {70, 80, 90}}));
    EXPECT_EQ(tree_builder::separators_of(store, tree.root_id()), (Keys{70}));
    EXPECT_EQ(tree_builder::children_of(store, tree.root_id()),
              (std::vector<bptree::PageId>{children.at(0), children.at(2)}));
    EXPECT_EQ(tree_builder::free_list_head(store), children.at(1));
}

// The leftmost leaf has no left sibling: its right sibling merges into it.
TEST(BTreeLeafMerge, LeftmostLeafMergesWithItsRightSibling) {
    expect_after_erase({{10, 20, 30}, {40, 50, 60}, {70, 80, 90}}, 10,
                       {{20, 30, 40, 50, 60}, {70, 80, 90}}, {70});
}

// The rightmost leaf merges into its left sibling; the merged leaf ends the chain.
TEST(BTreeLeafMerge, RightmostLeafMergesIntoItsLeftSibling) {
    expect_after_erase({{10, 20, 30}, {40, 50, 60}, {70, 80, 90}}, 80,
                       {{10, 20, 30}, {40, 50, 60, 70, 90}}, {40});
}

// A merge frees a page; the next split takes it back instead of growing the store.
TEST(BTreeLeafMerge, TheNextSplitReusesTheFreedPage) {
    Store store{1};
    Tree tree = tree_builder::build(store, {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}});
    erase_checked(tree, 50);
    // The builder's spare page is on the list too; insert until the splits used up both.
    const std::size_t pages = store.page_count();
    for (U64 k = 100; tree_builder::free_list_head(store).valid(); ++k) {
        ASSERT_TRUE(tree.insert(k, tree_builder::value_of(k)));
        tree.validate();
        expect_no_pins(tree.store());
    }
    EXPECT_EQ(store.page_count(), pages);
}

// ---- root collapse ---------------------------------------------------------------------

// Inserts every key (value_of(k)), checking each insert.
void insert_all(Tree& tree, const std::vector<U64>& keys) {
    for (const U64 k : keys) {
        ASSERT_TRUE(tree.insert(k, tree_builder::value_of(k))) << "key " << k;
    }
}

// Inserts first, first + 1, ... until the tree reaches `height`, validating after each.
void grow_to_height(Tree& tree, U64 first, std::uint32_t height) {
    for (U64 k = first; tree.height() < height; ++k) {
        ASSERT_TRUE(tree.insert(k, tree_builder::value_of(k))) << "key " << k;
        tree.validate();
        expect_no_pins(tree.store());
    }
}

// Erases every key in the given order, then checks the drained tree: height 1, size 0,
// and every page except the meta page and the root leaf on the free list.
void drain_and_check(Store& store, Tree& tree, const std::vector<U64>& order) {
    for (const U64 k : order) {
        erase_checked(tree, k);
    }
    EXPECT_EQ(tree.height(), 1U);
    EXPECT_TRUE(tree.empty());
    EXPECT_EQ(free_list_length(store), store.allocated_page_count() - 2);
}

// 1..7 inserted: leaves [1 2 3 4] and [5 6 7]. Erasing 7 redistributes ([1 2 3] [4 5 6]),
// erasing 6 merges the two leaves, the root loses its only separator and collapses: the
// merged leaf is the new root, and the old root and the right leaf are on the free list.
// Growing back to height 2 takes both pages again.
TEST(BTreeRootCollapse, LastMergeUnderTheRootMakesTheLeafTheRoot) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, {1, 2, 3, 4, 5, 6, 7});
    ASSERT_EQ(tree.height(), 2U);
    const auto children = tree_builder::children_of(store, tree.root_id());

    erase_checked(tree, 7);
    EXPECT_EQ(tree.height(), 2U);  // redistributed, nothing freed
    erase_checked(tree, 6);
    EXPECT_EQ(tree.height(), 1U);
    EXPECT_EQ(tree.root_id(), children.at(0));  // the left leaf kept its page
    EXPECT_EQ(tree_builder::leaves_of(store, tree), (std::vector<Keys>{{1, 2, 3, 4, 5}}));
    EXPECT_EQ(free_list_length(store), 2U);

    const std::size_t pages = store.page_count();
    grow_to_height(tree, 6, 2);
    EXPECT_EQ(free_list_length(store), 0U);
    EXPECT_EQ(store.page_count(), pages);
}

// A root with one separator left is fine and stays: the root is exempt from the minimum.
TEST(BTreeRootCollapse, RootWithOneSeparatorStays) {
    expect_after_erase({{10, 20, 30}, {40, 50, 60}, {70, 80, 90}}, 50,
                       {{10, 20, 30, 40, 60}, {70, 80, 90}}, {70});
}

// 20 ascending keys give a height-2 tree (6 leaves fit under one root). Erasing them all, in
// several random orders, ends at height 1, size 0, and every page except the meta page and
// the root leaf on the free list.
TEST(BTreeRootCollapse, DrainingAHeightTwoTreeInRandomOrder) {
    std::vector<U64> keys(20);
    std::iota(keys.begin(), keys.end(), U64{1});
    std::mt19937 rng{5};  // NOLINT(cert-msc32-c,cert-msc51-cpp): fixed seed, reproducible
    for (int round = 0; round < 20; ++round) {
        Store store{1};
        Tree tree = Tree::create(store);
        insert_all(tree, keys);
        ASSERT_EQ(tree.height(), 2U);
        std::ranges::shuffle(keys, rng);
        drain_and_check(store, tree, keys);
    }
}

// ---- inner redistribution and inner merge ---------------------------------------------

using Groups = std::vector<std::vector<Keys>>;

// Two inner nodes under the root; the erase merges two leaves in one of them, so that inner
// node drops to 1 key (minimum 2) and has to be fixed against its sibling.
void expect_inner_fix(const Groups& before, U64 k, const std::vector<Keys>& root_and_inners) {
    Store store{1};
    Tree tree = tree_builder::build(store, before);
    tree.validate();
    expect_no_pins(tree.store());
    erase_checked(tree, k);
    std::vector<Keys> got{tree_builder::separators_of(store, tree.root_id())};
    if (tree.height() == 3) {
        for (const bptree::PageId child : tree_builder::children_of(store, tree.root_id())) {
            got.push_back(tree_builder::separators_of(store, child));
        }
    }
    EXPECT_EQ(got, root_and_inners);
    expect_all_found(tree, tree_builder::leaves_of(store, tree));
}

// The right inner node [160 190] loses 160 to a leaf merge and drops to [190]. Its left
// sibling [40 70 100] can lend: the buffer is 40 70 100 | 130 | 190, so left keeps 40 70,
// 100 moves up into the root, and 130 (the old root separator) comes down into the right.
TEST(BTreeInnerRedistribute, BorrowsFromTheLeftThroughTheParent) {
    expect_inner_fix({{{10, 20, 30}, {40, 50, 60}, {70, 80, 90}, {100, 110, 120}},
                      {{130, 140, 150}, {160, 170, 180}, {190, 200, 210}}},
                     170, {{100}, {40, 70}, {130, 190}});
}

// The leftmost inner node [40 70] drops to [70] and borrows from its right sibling
// [130 160 190]: buffer 70 | 100 | 130 160 190, left gets 70 100, 130 moves up.
TEST(BTreeInnerRedistribute, LeftmostBorrowsFromTheRight) {
    expect_inner_fix({{{10, 20, 30}, {40, 50, 60}, {70, 80, 90}},
                      {{100, 110, 120}, {130, 140, 150}, {160, 170, 180}, {190, 200, 210}}},
                     50, {{130}, {70, 100}, {160, 190}});
}

// Both inner nodes at the minimum: the left one drops to [70] and merges with [130 160].
// The root separator 100 is pulled down between them: 1 + 1 + 2 = 4 keys. The root is left
// with no separator and collapses, so the merged node is the new root at height 2.
TEST(BTreeInnerMerge, PullsTheSeparatorDownAndCollapsesTheRoot) {
    Store store{1};
    Tree tree =
        tree_builder::build(store, Groups{{{10, 20, 30}, {40, 50, 60}, {70, 80, 90}},
                                          {{100, 110, 120}, {130, 140, 150}, {160, 170, 180}}});
    const auto inners = tree_builder::children_of(store, tree.root_id());
    erase_checked(tree, 50);
    EXPECT_EQ(tree.height(), 2U);
    EXPECT_EQ(tree.root_id(), inners.at(0));  // the left inner node kept its page
    EXPECT_EQ(tree_builder::separators_of(store, tree.root_id()), (Keys{70, 100, 130, 160}));
    // Freed: a leaf, the right inner node and the old root, plus the builder's spare page.
    EXPECT_EQ(free_list_length(store), 4U);
}

// Height 3 with three inner nodes. Erasing 140 merges [130 150] into [100 110 120], so the
// middle inner node [130 160] drops to [160]; both siblings are at the minimum, so it merges
// into the left one: 40 70 | 100 (pulled down) | 160. The root keeps one separator.
TEST(BTreeInnerMerge, MiddleInnerNodeMergesIntoTheLeftOne) {
    expect_inner_fix({{{10, 20, 30}, {40, 50, 60}, {70, 80, 90}},
                      {{100, 110, 120}, {130, 140, 150}, {160, 170, 180}},
                      {{190, 200, 210}, {220, 230, 240}, {250, 260, 270}}},
                     140, {{190}, {40, 70, 100, 160}, {220, 250}});
}

// ---- whole trees ------------------------------------------------------------------------

// Every key of order[first..] is still in the tree.
template <typename T>
void expect_found_from(const T& tree, const std::vector<U64>& order, std::size_t first) {
    for (std::size_t j = first; j < order.size(); ++j) {
        ASSERT_TRUE(tree.contains(order.at(j))) << "key " << order.at(j);
    }
}

// Erases every key in `order` from a tree that holds them all. Validates every
// `validate_every` erases and checks then that every remaining key is still found; the
// height may drop by at most 1 per erase.
template <typename T>
void erase_all(T& tree, const std::vector<U64>& order, std::size_t validate_every) {
    std::uint32_t height = tree.height();
    for (std::size_t i = 0; i < order.size(); ++i) {
        ASSERT_TRUE(tree.erase(order.at(i))) << "key " << order.at(i);
        ASSERT_LE(height - tree.height(), 1U) << "erase " << i;
        height = tree.height();
        if ((i + 1) % validate_every == 0) {
            tree.validate();
            expect_no_pins(tree.store());
            expect_found_from(tree, order, i + 1);
        }
    }
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_TRUE(tree.empty());
    EXPECT_EQ(tree.height(), 1U);
}

std::vector<U64> one_to(U64 n) {
    std::vector<U64> keys(n);
    std::iota(keys.begin(), keys.end(), U64{1});
    return keys;
}

enum class Order : std::uint8_t { Ascending, Descending, Shuffled };

std::vector<U64> erase_order(U64 n, Order order) {
    std::vector<U64> keys = one_to(n);
    if (order == Order::Descending) {
        std::ranges::reverse(keys);
    } else if (order == Order::Shuffled) {
        std::mt19937 rng{11};  // NOLINT(cert-msc32-c,cert-msc51-cpp): fixed seed, reproducible
        std::ranges::shuffle(keys, rng);
    }
    return keys;
}

// 2,000 keys on 128-byte pages give height 4 or more, so every level redistributes and
// merges.
void drain_small_pages(Order order) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, erase_order(2000, Order::Shuffled));
    tree.validate();
    expect_no_pins(tree.store());
    ASSERT_GE(tree.height(), 4U);
    erase_all(tree, erase_order(2000, order), 100);
    EXPECT_EQ(free_list_length(store), store.allocated_page_count() - 2);
}

TEST(BTreeEraseAll, AscendingOn128BytePages) { drain_small_pages(Order::Ascending); }
TEST(BTreeEraseAll, DescendingOn128BytePages) { drain_small_pages(Order::Descending); }
TEST(BTreeEraseAll, ShuffledOn128BytePages) { drain_small_pages(Order::Shuffled); }

// The same on 4 KiB pages: 100,000 keys, height 3.
TEST(BTreeEraseAll, ShuffledOn4KiBPages) {
    using BigTree = bptree::BTree<U64, U64, std::less<>, 4096>;
    bptree::InMemoryPageStore<4096> store{1};
    BigTree tree = BigTree::create(store);
    for (const U64 k : erase_order(100'000, Order::Shuffled)) {
        ASSERT_TRUE(tree.insert(k, k));
    }
    ASSERT_EQ(tree.height(), 3U);
    std::vector<U64> order = one_to(100'000);
    std::mt19937 rng{3};  // NOLINT(cert-msc32-c,cert-msc51-cpp): fixed seed, reproducible
    std::ranges::shuffle(order, rng);
    erase_all(tree, order, 10'000);
}

}  // namespace