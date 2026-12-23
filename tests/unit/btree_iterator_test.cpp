//
// Created by luka-piljic on 16/12/2026.
//

// The tree's iterator: one leaf guard plus a slot. Walks the whole tree in key order, crosses
// leaf boundaries along next_leaf, and leaves no page pinned once it is gone.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <concepts>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <ranges>
#include <utility>
#include <vector>

#include "support/pins.hpp"
#include "support/tree_walk.hpp"

namespace {

using bptree::test::expect_no_pins;
using U64 = std::uint64_t;

using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
using Entries = std::vector<std::pair<U64, U64>>;

// The two configurations the concepts must hold for: a small integer tree and a 16-byte key.
using Char16 = std::array<char, 16>;
using Char16Tree = bptree::BTree<Char16, U64, std::less<>, 256>;
static_assert(std::forward_iterator<Tree::iterator>);
static_assert(std::forward_iterator<Char16Tree::iterator>);
static_assert(std::bidirectional_iterator<Tree::iterator>);
static_assert(std::bidirectional_iterator<Char16Tree::iterator>);
static_assert(std::ranges::bidirectional_range<Tree>);
static_assert(std::ranges::bidirectional_range<const Char16Tree>);
static_assert(std::is_same_v<std::iter_value_t<Tree::iterator>, std::pair<U64, U64>>);
// Legacy algorithms see an input iterator: *it is a prvalue (see iterator.hpp).
static_assert(std::is_same_v<std::iterator_traits<Tree::iterator>::iterator_category,
                             std::input_iterator_tag>);
static_assert(std::is_nothrow_move_constructible_v<Tree::iterator>);

Entries scan_all(const Tree& tree) {
    Entries out;
    for (auto it = tree.begin(); it != tree.end(); ++it) {
        out.push_back(*it);
    }
    return out;
}

Entries sequence(U64 first, U64 last) {
    Entries out;
    for (U64 k = first; k <= last; ++k) {
        out.emplace_back(k, k * 10);
    }
    return out;
}

void insert_all(Tree& tree, const Entries& entries) {
    for (const auto& [k, v] : entries) {
        ASSERT_TRUE(tree.insert(k, v));
    }
}

TEST(BTreeIterator, EmptyTreeBeginIsEnd) {
    Store store{1};
    const Tree tree = Tree::create(store);
    EXPECT_TRUE(tree.begin() == tree.end());
    EXPECT_TRUE(scan_all(tree).empty());
    expect_no_pins(store);
}

TEST(BTreeIterator, OneKey) {
    Store store{1};
    Tree tree = Tree::create(store);
    ASSERT_TRUE(tree.insert(7, 70));
    auto it = tree.begin();
    ASSERT_TRUE(it != tree.end());
    EXPECT_EQ(*it, (std::pair<U64, U64>{7, 70}));
    EXPECT_EQ(it.key(), 7U);
    EXPECT_EQ(it->second, 70U);
    ++it;
    EXPECT_TRUE(it == tree.end());
    expect_no_pins(store);  // ++ past the last key let the leaf go
}

TEST(BTreeIterator, ExactlyOneFullLeaf) {
    Store store{1};
    Tree tree = Tree::create(store);
    const Entries entries = sequence(1, Tree::Leaf::kCapacity);
    insert_all(tree, entries);
    ASSERT_EQ(tree.height(), 1U);
    EXPECT_EQ(scan_all(tree), entries);
    expect_no_pins(store);
}

// One key more than a leaf holds: the scan has to cross one leaf boundary.
TEST(BTreeIterator, CrossesTheBoundaryBetweenTwoLeaves) {
    Store store{1};
    Tree tree = Tree::create(store);
    const Entries entries = sequence(1, Tree::Leaf::kCapacity + 1);
    insert_all(tree, entries);
    ASSERT_EQ(tree.height(), 2U);
    EXPECT_EQ(scan_all(tree), entries);
    expect_no_pins(store);
}

// Step by step: exactly one page pinned while the iterator lives, on whichever leaf it stands
// on, and none once it reached end().
TEST(BTreeIterator, HoldsExactlyOnePinWhileItWalks) {
    Store store{1};
    Tree tree = Tree::create(store);
    const Entries entries = sequence(1, 3 * Tree::Leaf::kCapacity);
    insert_all(tree, entries);
    ASSERT_GE(tree.height(), 2U);
    auto it = tree.begin();
    for (std::size_t i = 0; i < entries.size(); ++i, ++it) {
        EXPECT_EQ(store.pinned_count(), 1U) << "at entry " << i;
        EXPECT_EQ(*it, entries.at(i));
    }
    EXPECT_TRUE(it == tree.end());
    EXPECT_EQ(store.pinned_count(), 0U);
}

TEST(BTreeIterator, ThousandRandomKeysComeOutSorted) {
    Store store{1};
    Tree tree = Tree::create(store);
    std::map<U64, U64> map;
    std::mt19937_64 rng{42};
    while (map.size() < 1000) {
        const U64 k = rng() % 100'000;
        const U64 v = rng();
        EXPECT_EQ(tree.insert(k, v), map.emplace(k, v).second);
    }
    const Entries expected(map.begin(), map.end());
    EXPECT_TRUE(std::ranges::equal(tree, expected));
    EXPECT_EQ(scan_all(tree), bptree::test::collect_entries(store, tree));
    EXPECT_EQ(static_cast<std::size_t>(std::ranges::distance(tree)), map.size());
    expect_no_pins(store);
}

TEST(BTreeIterator, RangeForWithStructuredBindings) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 50));
    U64 key_sum = 0;
    U64 value_sum = 0;
    for (const auto [k, v] : tree) {
        key_sum += k;
        value_sum += v;
    }
    EXPECT_EQ(key_sum, 50U * 51U / 2U);
    EXPECT_EQ(value_sum, key_sum * 10U);
    expect_no_pins(store);
}

// A copy fixes the same leaf again: the pin count shows it, and drops back when the copy dies.
TEST(BTreeIterator, CopyPinsTheLeafASecondTime) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 20));
    const auto it = tree.begin();
    const bptree::PageId leaf = bptree::test::leftmost_leaf(store, tree);
    EXPECT_EQ(store.pin_count(leaf), 1U);
    {
        const auto copy = it;  // NOLINT(performance-unnecessary-copy-initialization): the point
        EXPECT_EQ(store.pin_count(leaf), 2U);
        EXPECT_TRUE(copy == it);
        EXPECT_EQ(*copy, *it);
    }
    EXPECT_EQ(store.pin_count(leaf), 1U);

    // Copy assignment unfixes what the target held; moves steal the guard.
    auto other = tree.begin();
    std::ranges::advance(other, 10);  // a later leaf
    other = it;
    EXPECT_EQ(store.pin_count(leaf), 2U);
    EXPECT_EQ(store.pinned_count(), 1U);
    auto moved = std::move(other);
    EXPECT_EQ(store.pin_count(leaf), 2U);
    EXPECT_TRUE(moved == it);
}

TEST(BTreeIterator, PostIncrementReturnsTheOldPosition) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 3));
    auto it = tree.begin();
    const auto old = it++;
    EXPECT_EQ(old.key(), 1U);
    EXPECT_EQ(it.key(), 2U);
}

TEST(BTreeIterator, EndIteratorsAreEqual) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 10));
    EXPECT_TRUE(tree.end() == tree.end());
    EXPECT_TRUE(Tree::iterator{} == tree.end());  // singular iterators compare as end()
    EXPECT_FALSE(tree.begin() == tree.end());
}

TEST(BTreeIterator, WorksWithSixteenByteKeys) {
    bptree::InMemoryPageStore<256> store{1};
    Char16Tree tree = Char16Tree::create(store);
    std::map<Char16, U64> map;
    for (U64 i = 0; i < 300; ++i) {
        Char16 key{};
        const U64 n = (i * 7919) % 1000;  // a permutation of the first keys, out of order
        for (std::size_t d = 0; d < key.size(); ++d) {
            key.at(key.size() - 1 - d) = static_cast<char>('0' + ((n >> (4 * d)) & 0xFU));
        }
        EXPECT_EQ(tree.insert(key, i), map.emplace(key, i).second);
    }
    const std::vector<std::pair<Char16, U64>> expected(map.begin(), map.end());
    EXPECT_TRUE(std::ranges::equal(tree, expected));
    expect_no_pins(store);
}

// ---- invalidation (debug builds) ----------------------------------------------------------

// Every modification invalidates every iterator; using one afterwards dies with the message.
// The iterator must also be gone before the modification (rule 3 in iterator.hpp), so each
// misuse runs inside the death test's child process only. One test per kind of misuse.
class BTreeIteratorDeathTest : public ::testing::Test {
   protected:
    void SetUp() override {
#ifdef NDEBUG
        GTEST_SKIP() << "the modification counter is compiled out in release builds";
#endif
        insert_all(tree_, sequence(1, 20));
    }

    Tree& tree() { return tree_; }

    static constexpr const char* kMessage = "iterator used after the tree was modified";

   private:
    Store store_{1};
    Tree tree_ = Tree::create(store_);
};

// Erases the keys from `first` down to 1: the tree shrinks from its right edge.
void erase_down_from(Tree& tree, U64 first) {
    for (U64 k = first; k > 0; --k) {
        (void)tree.erase(k);
    }
}

TEST_F(BTreeIteratorDeathTest, IncrementAfterInsertDies) {
    EXPECT_DEATH(
        {
            auto it = tree().begin();
            (void)tree().insert(100, 1);
            ++it;
        },
        kMessage);
}

TEST_F(BTreeIteratorDeathTest, DereferenceAfterEraseDies) {
    EXPECT_DEATH(
        {
            const auto it = tree().find(5);
            (void)tree().erase(15);
            (void)*it;
        },
        kMessage);
}

TEST_F(BTreeIteratorDeathTest, OverwriteWithInsertOrAssignInvalidatesToo) {
    EXPECT_DEATH(
        {
            const auto it = tree().find(5);
            (void)tree().insert_or_assign(5, 99);
            (void)it.key();
        },
        kMessage);
}

TEST_F(BTreeIteratorDeathTest, EndIsInvalidatedToo) {
    EXPECT_DEATH(
        {
            const auto end = tree().end();
            (void)tree().erase(3);
            (void)(tree().begin() == end);
        },
        kMessage);
}

// What does not modify, does not invalidate: a failed insert or erase changes nothing.
TEST(BTreeIterator, NoOpCallsKeepIteratorsValid) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 20));
    auto it = tree.find(5);
    EXPECT_FALSE(tree.insert(5, 1));  // exists: nothing changed
    EXPECT_FALSE(tree.erase(1000));   // absent: nothing changed
    ++it;
    EXPECT_EQ(it.key(), 6U);
}

// A fresh iterator taken after the modification works.
TEST(BTreeIterator, FreshIteratorAfterModification) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 20));
    { const auto before = tree.begin(); }  // gone before the modification, as the rules say
    ASSERT_TRUE(tree.erase(1));
    ASSERT_TRUE(tree.insert(0, 0));
    EXPECT_EQ(tree.begin().key(), 0U);
    expect_no_pins(store);
}

// Why rule 3 exists: an iterator pinned on a leaf that erase merges away. Merges keep the left
// page and free the right one, so an iterator on the rightmost leaf is freed eventually when
// the tree shrinks from the right; free_node finds the second pin.
TEST_F(BTreeIteratorDeathTest, MergingAwayAPinnedLeafDies) {
    EXPECT_DEATH(
        {
            const auto it = tree().find(20);  // the rightmost leaf, pinned
            erase_down_from(tree(), 20);
        },
        "still pinned elsewhere");
}

// ---- reverse iteration ---------------------------------------------------------------------

Entries scan_reverse(const Tree& tree) {
    Entries out;
    for (const auto& entry : std::views::reverse(tree)) {
        out.push_back(entry);
    }
    return out;
}

// Reverse scans walk prev_leaf only, so a wrong prev_leaf after a split or a merge shows here
// and nowhere else (forward scans only use next_leaf).
void expect_reverse_matches(const Tree& tree, const std::map<U64, U64>& map) {
    const Entries expected(map.rbegin(), map.rend());
    EXPECT_EQ(scan_reverse(tree), expected);
    Entries via_rbegin;
    for (auto it = tree.rbegin(); it != tree.rend(); ++it) {
        via_rbegin.push_back(*it);
    }
    EXPECT_EQ(via_rbegin, expected);
    expect_no_pins(tree.store());
}

// The supported ways to step back from end() (std::prev and std::advance with a negative
// count read the C++17 input category and do not move back; see iterator.hpp).
TEST(BTreeIterator, RangesPrevAndAdvanceStepBackwards) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 40));
    EXPECT_EQ(std::ranges::prev(tree.end()).key(), 40U);
    EXPECT_EQ(std::ranges::prev(tree.end(), 15).key(), 26U);  // crosses leaves (capacity 6)
    {
        auto it = tree.end();
        std::ranges::advance(it, -40);
        EXPECT_TRUE(it == tree.begin());
    }  // the iterator pins its leaf until here
    expect_no_pins(tree.store());
}

TEST(BTreeIterator, DecrementFromEndGivesTheLargestKey) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 40));
    EXPECT_EQ((--tree.end()).key(), 40U);
    auto it = tree.end();
    const auto old = it--;
    EXPECT_TRUE(old == tree.end());
    EXPECT_EQ(it.key(), 40U);
}

// -> works through std::reverse_iterator too: its -> returns iterator_traits::pointer, which
// is the arrow proxy (it was void, and rbegin()->first did not compile).
TEST(BTreeIterator, ArrowWorksOnForwardAndReverseIterators) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 20));
    EXPECT_EQ(tree.begin()->first, 1U);
    EXPECT_EQ(tree.find(7)->second, tree.get(7));
    EXPECT_EQ(tree.rbegin()->first, 20U);
    EXPECT_EQ(std::next(tree.rbegin(), 3)->first, 17U);
    static_assert(std::same_as<std::iterator_traits<Tree::iterator>::pointer,
                               bptree::detail::ArrowProxy<Tree::value_type>>);
}

// ++ then -- (and -- then ++) returns to the same position.
void expect_round_trips(const Tree& tree, const Tree::iterator& it) {
    auto there_and_back = it;
    ++there_and_back;
    --there_and_back;
    EXPECT_TRUE(there_and_back == it) << "at key " << it.key();
    if (it == tree.begin()) {
        return;
    }
    auto back_and_there = it;
    --back_and_there;
    EXPECT_EQ(back_and_there.key() + 1, it.key());
    ++back_and_there;
    EXPECT_TRUE(back_and_there == it) << "at key " << it.key();
}

// At every slot, so also at every leaf boundary in both directions.
TEST(BTreeIterator, IncrementThenDecrementIsTheSamePosition) {
    Store store{1};
    Tree tree = Tree::create(store);
    insert_all(tree, sequence(1, 5 * Tree::Leaf::kCapacity));
    ASSERT_GE(tree.height(), 2U);
    for (auto it = tree.begin(); it != tree.end(); ++it) {
        expect_round_trips(tree, it);
    }
    expect_no_pins(store);
}

class BTreeReverse : public ::testing::TestWithParam<bptree::MergePolicy> {};

// After many splits (random inserts) and then many erases with merges and redistribution.
TEST_P(BTreeReverse, MatchesTheMapInReverse) {
    Store store{1};
    Tree tree = Tree::create(store, GetParam());
    std::map<U64, U64> map;
    std::mt19937_64 rng{7};
    while (map.size() < 2000) {
        const U64 k = rng() % 10'000;
        EXPECT_EQ(tree.insert(k, k), map.emplace(k, k).second);
    }
    expect_reverse_matches(tree, map);

    std::vector<U64> keys;
    keys.reserve(map.size());
    for (const auto& [k, v] : map) {
        keys.push_back(k);
    }
    std::ranges::shuffle(keys, rng);
    keys.resize(keys.size() * 9 / 10);  // the tree shrinks to a tenth
    for (std::size_t i = 0; i < keys.size(); ++i) {
        ASSERT_TRUE(tree.erase(keys.at(i)));
        map.erase(keys.at(i));
        if (i % 200 == 0) {
            expect_reverse_matches(tree, map);
        }
    }
    tree.validate();
    expect_reverse_matches(tree, map);
}

INSTANTIATE_TEST_SUITE_P(Policies, BTreeReverse,
                         ::testing::Values(bptree::MergePolicy::Eager,
                                           bptree::MergePolicy::OnlyWhenEmpty),
                         [](const ::testing::TestParamInfo<bptree::MergePolicy>& param_info) {
                             return param_info.param == bptree::MergePolicy::Eager
                                        ? "Eager"
                                        : "OnlyWhenEmpty";
                         });

TEST_F(BTreeIteratorDeathTest, DecrementOfBeginDies) {
    EXPECT_DEATH(
        {
            auto it = tree().begin();
            --it;
        },
        "-- on begin");
}

TEST(BTreeIteratorEmptyDeathTest, DecrementOfEndOfAnEmptyTreeDies) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const Tree tree = Tree::create(store);
    EXPECT_DEATH(
        {
            auto it = tree.end();
            --it;
        },
        "-- on begin");
#endif
}

}  // namespace
