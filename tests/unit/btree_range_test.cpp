//
// Created by luka-piljic on 16/12/2026.
//

// tree.range(lo, hi): a view over [lo, hi), an iterator plus a sentinel that holds hi. Every
// case is compared with the same half-open range of a std::map, and every scan must leave no
// page pinned, also when it stops early (take, break) in the middle of a leaf.

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <concepts>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <ranges>
#include <type_traits>
#include <utility>
#include <vector>

#include "support/pins.hpp"

namespace {

using bptree::test::expect_no_pins;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
using Map = std::map<U64, U64>;
using Entries = std::vector<std::pair<U64, U64>>;
using Range = decltype(std::declval<const Tree&>().range(0, 0));

static_assert(std::sentinel_for<Tree::sentinel, Tree::iterator>);
static_assert(std::ranges::forward_range<Range>);
static_assert(std::ranges::bidirectional_range<Range>);
static_assert(std::ranges::view<Range>);
// The price of the sentinel: begin and end differ in type, so no std::views::reverse.
static_assert(!std::ranges::common_range<Range>);

// Keys 10, 20, ..., 600 (100 leaves' worth of probes): ranges start and end on keys,
// between keys and between leaves.
class BTreeRange : public ::testing::Test {
   protected:
    void SetUp() override {
        for (U64 k = 10; k <= 600; k += 10) {
            ASSERT_TRUE(tree_.insert(k, k * 3));
            map_.emplace(k, k * 3);
        }
        ASSERT_GE(tree_.height(), 3U);
    }

    // The map's [lo, hi).
    [[nodiscard]] Entries expected(U64 lo, U64 hi) const {
        return {map_.lower_bound(lo), map_.lower_bound(hi)};
    }

    [[nodiscard]] Entries collect(U64 lo, U64 hi) const {
        Entries out;
        for (const auto& entry : tree_.range(lo, hi)) {
            out.push_back(entry);
        }
        return out;
    }

    void expect_range(U64 lo, U64 hi) {
        EXPECT_EQ(collect(lo, hi), expected(lo, hi)) << "range(" << lo << ", " << hi << ")";
        expect_no_pins(store_);
    }

    [[nodiscard]] const Tree& tree() const { return tree_; }
    [[nodiscard]] const Store& store() const { return store_; }

   private:
    Store store_{1};
    Tree tree_ = Tree::create(store_);
    Map map_;
};

TEST_F(BTreeRange, EmptyRanges) {
    expect_range(100, 100);  // lo == hi, on a key
    expect_range(105, 105);  // lo == hi, between keys
    expect_range(101, 109);  // nothing in between
    expect_range(0, 10);     // below all keys, hi on the first key
    expect_range(700, 800);  // above all keys
    EXPECT_TRUE(tree().range(42, 42).empty());
}

TEST_F(BTreeRange, BoundaryCases) {
    expect_range(0, 1000);    // lo below all keys, hi above: everything
    expect_range(10, 600);    // hi itself excluded
    expect_range(10, 601);    // now included
    expect_range(55, 365);    // both between keys, spans many leaves
    expect_range(300, 310);   // exactly one key
    expect_range(595, 1000);  // the last key only
}

// Every lo and hi in steps of 5 from below to above the keys: on keys, between keys, and
// (because a leaf holds 6 keys) on and between every leaf boundary.
TEST_F(BTreeRange, EveryPairOfBounds) {
    for (U64 lo = 0; lo <= 620; lo += 5) {
        for (U64 hi = lo; hi <= 620; hi += 35) {
            EXPECT_EQ(collect(lo, hi), expected(lo, hi)) << "range(" << lo << ", " << hi << ")";
        }
    }
    expect_no_pins(store());
}

TEST_F(BTreeRange, ComposesWithRangesAlgorithmsAndViews) {
    std::vector<U64> keys;
    {
        // The view owns its begin iterator, so it pins one leaf for as long as it lives.
        const auto r = tree().range(100, 400);
        EXPECT_EQ(store().pinned_count(), 1U);
        EXPECT_EQ(std::ranges::count_if(r, [](const auto& e) { return e.first % 20 == 0; }), 15);
        for (const U64 k : r | std::views::keys) {
            keys.push_back(k);
        }
    }
    EXPECT_EQ(keys.size(), 30U);
    EXPECT_EQ(keys.front(), 100U);
    EXPECT_EQ(keys.back(), 390U);

    expect_no_pins(store());
}

TEST_F(BTreeRange, ComposesWithTransform) {
    std::vector<U64> doubled;
    for (const U64 v :
         tree().range(10, 40) | std::views::transform([](const auto& e) { return e.second * 2; })) {
        doubled.push_back(v);
    }
    EXPECT_EQ(doubled, (std::vector<U64>{60, 120, 180}));
    expect_no_pins(store());
}

// take and break both destroy the iterator in the middle of a leaf: its pin must go with it.
TEST_F(BTreeRange, StoppingEarlyLeavesNoPin) {
    std::vector<U64> first_five;
    for (const auto& [k, v] : tree().range(25, 600) | std::views::take(5)) {
        first_five.push_back(k);
    }
    EXPECT_EQ(first_five, (std::vector<U64>{30, 40, 50, 60, 70}));
    expect_no_pins(store());

    U64 last = 0;
    for (const auto& [k, v] : tree().range(0, 1000)) {
        last = k;
        if (k == 230) {
            break;
        }
    }
    EXPECT_EQ(last, 230U);
    expect_no_pins(store());
}

// A reverse partial scan: the two-iterator subrange is a common range, so views::reverse
// works; it pins two leaves while it lives (see range.hpp).
TEST_F(BTreeRange, ReversePartialScanWithTwoIterators) {
    const std::ranges::subrange both{tree().lower_bound(100), tree().lower_bound(160)};
    static_assert(std::ranges::common_range<decltype(both)>);
    Entries got;
    for (const auto& e : both | std::views::reverse) {
        got.push_back(e);
    }
    Entries want = expected(100, 160);
    std::ranges::reverse(want);
    EXPECT_EQ(got, want);
}

// A comparator with state and no default constructor: the sentinel compares with the tree's
// comparator instead of a default-constructed copy of its own, so such a tree compiles, and
// a descending tree's range(lo, hi) runs from lo down to (not including) hi.
struct Direction {
    explicit Direction(bool ascending) : ascending_{ascending} {}
    [[nodiscard]] bool operator()(U64 a, U64 b) const { return ascending_ ? a < b : b < a; }
    bool ascending_;
};
static_assert(!std::default_initializable<Direction>);

TEST(BTreeRangeComparator, StatefulComparatorWithoutDefaultConstructor) {
    using DescTree = bptree::BTree<U64, U64, Direction, 128>;
    Store store{1};
    DescTree tree = DescTree::create(store, bptree::MergePolicy::Eager, bptree::SplitPolicy::Half,
                                     Direction{false});
    std::map<U64, U64, Direction> map{Direction{false}};
    for (U64 k = 10; k <= 600; k += 10) {
        ASSERT_TRUE(tree.insert(k, k * 3));
        map.emplace(k, k * 3);
    }
    tree.validate();
    for (const auto& [lo, hi] : {std::pair<U64, U64>{600, 0}, {455, 205}, {300, 300}, {15, 0}}) {
        Entries got;
        for (const auto& entry : tree.range(lo, hi)) {
            got.push_back(entry);
        }
        const Entries want(map.lower_bound(lo), map.lower_bound(hi));
        EXPECT_EQ(got, want) << "range(" << lo << ", " << hi << ")";
    }
    EXPECT_EQ(tree.begin().key(), 600U);
    EXPECT_FALSE(tree.key_comp()(10, 20));
    expect_no_pins(store);
}

TEST(BTreeRangeComparator, CapturingLambda) {
    // Keys ordered by distance from 300, then by value. The init-capture makes the closure
    // hold state (a plain constant would not need to be captured at all).
    const auto by_distance = [pivot = U64{300}](U64 a, U64 b) {
        const U64 da = a > pivot ? a - pivot : pivot - a;
        const U64 db = b > pivot ? b - pivot : pivot - b;
        return da != db ? da < db : a < b;
    };
    using Compare = std::remove_const_t<decltype(by_distance)>;
    static_assert(!std::semiregular<Compare>);
    using LambdaTree = bptree::BTree<U64, U64, Compare, 128>;
    Store store{1};
    LambdaTree tree = LambdaTree::create(store, bptree::MergePolicy::Eager,
                                         bptree::SplitPolicy::Half, by_distance);
    std::map<U64, U64, Compare> map{by_distance};
    for (U64 k = 0; k <= 600; k += 7) {
        ASSERT_TRUE(tree.insert(k, k));
        map.emplace(k, k);
    }
    tree.validate();
    Entries got;
    for (const auto& entry : tree.range(301, 140)) {
        got.push_back(entry);
    }
    const Entries want(map.lower_bound(301), map.lower_bound(140));
    EXPECT_FALSE(want.empty());
    EXPECT_EQ(got, want);
    expect_no_pins(store);
}

TEST(BTreeRangeDeathTest, HiBelowLoDies) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const Tree tree = Tree::create(store);
    EXPECT_DEATH((void)tree.range(10, 5), "lo <= hi");
#endif
}

}  // namespace
