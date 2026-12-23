//
// Created by luka-piljic on 16/12/2026.
//

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "support/pins.hpp"

namespace {
using bptree::test::expect_no_pins;

using bptree::Mode;
using bptree::PageId;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
static_assert(Tree::Leaf::kCapacity == 6 && Tree::Leaf::kMinFill == 3);

// Erases k (it must be present), validates the whole tree and checks k is gone.
void erase_checked(Tree& tree, U64 k) {
    EXPECT_TRUE(tree.erase(k)) << "key " << k;
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_FALSE(tree.contains(k)) << "key " << k;
}

// The keys lo, lo + step, ..., hi. A struct, so the three numbers can't be swapped.
struct Range {
    U64 lo;
    U64 hi;
    U64 step;
};

// Inserts every key of the range with value k * 100.
void insert_range(Tree& tree, Range r) {
    for (U64 k = r.lo; k <= r.hi; k += r.step) {
        ASSERT_TRUE(tree.insert(k, k * 100)) << "key " << k;
    }
}

// Every key of the range except `gone` is found with its value.
void expect_range_except(const Tree& tree, Range r, U64 gone) {
    for (U64 k = r.lo; k <= r.hi; k += r.step) {
        const std::optional<U64> expected = k == gone ? std::nullopt : std::optional<U64>{k * 100};
        EXPECT_EQ(tree.get(k), expected) << "key " << k;
    }
}

std::array<std::byte, 128> page_bytes(Store& store, PageId id) {
    const auto guard = store.fix(id, Mode::Read);
    std::array<std::byte, 128> copy{};
    std::ranges::copy(guard.bytes(), copy.begin());
    return copy;
}

std::vector<U64> root_separators(Store& store, const Tree& tree) {
    const auto guard = store.fix(tree.root_id(), Mode::Read);
    const Tree::Inner* root = bptree::as_inner<U64>(guard.bytes());
    return {root->keys.begin(), root->keys.begin() + root->header.count};
}

void erase_then_reinsert(Tree& tree, U64 k, U64 value) {
    erase_checked(tree, k);
    EXPECT_FALSE(tree.erase(k));  // a second erase of the same key misses
    EXPECT_TRUE(tree.insert(k, value));
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(tree.get(k), std::optional<U64>{value});
}

TEST(BTreeErase, RootLeafDownToEmptyAndBack) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_range(tree, {.lo = 1, .hi = 6, .step = 1});
    for (const U64 k : {3U, 1U, 6U, 2U, 5U, 4U}) {  // front, middle and back of the leaf
        erase_checked(tree, k);
    }
    EXPECT_TRUE(tree.empty());
    EXPECT_EQ(tree.height(), 1U);

    EXPECT_TRUE(tree.insert(7, 700));
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(tree.get(7), std::optional<U64>{700});
}

TEST(BTreeErase, EraseOnAnEmptyTreeReturnsFalse) {
    Store store{1};
    Tree tree = Tree::create(store);
    EXPECT_FALSE(tree.erase(42));
    tree.validate();
    expect_no_pins(tree.store());
}

// A miss changes nothing: same size, and the leaf is byte for byte what it was. This is the
// test that catches a shift on the wrong side of slot.
TEST(BTreeErase, MissLeavesTheLeafUntouched) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_range(tree, {.lo = 10, .hi = 40, .step = 10});
    const PageId leaf = tree.root_id();
    const auto before = page_bytes(store, leaf);
    for (const U64 k : {5U, 15U, 25U, 35U, 45U}) {  // before, between and after every key
        EXPECT_FALSE(tree.erase(k)) << "key " << k;
    }
    EXPECT_EQ(page_bytes(store, leaf), before);
    EXPECT_EQ(tree.size(), 4U);
    tree.validate();
    expect_no_pins(tree.store());
}

// Height 2 with leaves [10 20 30 40] and [50 60 70 80], separator 50. Erasing 50 leaves a
// stale separator: 50 is no longer a key, but it still routes 60..80 right and 10..40 left.
TEST(BTreeErase, StaleSeparatorStillRoutes) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_range(tree, {.lo = 10, .hi = 80, .step = 10});
    ASSERT_EQ(tree.height(), 2U);
    ASSERT_EQ(root_separators(store, tree), (std::vector<U64>{50}));

    erase_checked(tree, 50);
    EXPECT_EQ(root_separators(store, tree), (std::vector<U64>{50}));  // untouched
    expect_range_except(tree, {.lo = 10, .hi = 80, .step = 10}, 50);
    // A re-insert of 50 goes right of the separator, into the right leaf, as before.
    EXPECT_TRUE(tree.insert(50, 5000));
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(tree.get(50), std::optional<U64>{5000});
}

TEST(BTreeErase, EraseAndReinsertTheSameKeyManyTimes) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_range(tree, {.lo = 10, .hi = 80, .step = 10});
    for (U64 round = 0; round < 100; ++round) {
        erase_then_reinsert(tree, 40, round);
    }
    EXPECT_EQ(tree.size(), 8U);
}

}  // namespace