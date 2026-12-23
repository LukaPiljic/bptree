//
// Created by luka-piljic on 16/12/2026.
//

// find, lower_bound and upper_bound: one descent that ends in an iterator. Every probe is
// compared with std::map's same call, on a tree with keys 10, 20, ..., so that probes fall
// below all keys, above all keys, on keys, between keys and between leaves.

#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include "support/pins.hpp"
#include "support/tree_walk.hpp"

namespace {

using bptree::MergePolicy;
using bptree::test::expect_no_pins;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
using Map = std::map<U64, U64>;

constexpr U64 kStep = 10;
constexpr U64 kLast = 1000;  // keys 10, 20, ..., 1000: about 17 leaves, height 3

// The key an iterator stands on, or nullopt for end(); the same for a map iterator.
std::optional<U64> key_of(const Tree& tree, const Tree::iterator& it) {
    return it == tree.end() ? std::nullopt : std::optional<U64>{it.key()};
}
std::optional<U64> key_of(const Map& map, Map::const_iterator it) {
    return it == map.end() ? std::nullopt : std::optional<U64>{it->first};
}

// One probe, all three calls, plus get/contains cross-checked against find and the value
// find() lands on.
void expect_probe_matches(const Tree& tree, const Map& map, U64 k) {
    EXPECT_EQ(key_of(tree, tree.lower_bound(k)), key_of(map, map.lower_bound(k)))
        << "lower_bound(" << k << ")";
    EXPECT_EQ(key_of(tree, tree.upper_bound(k)), key_of(map, map.upper_bound(k)))
        << "upper_bound(" << k << ")";
    const auto found = tree.find(k);
    EXPECT_EQ(key_of(tree, found), key_of(map, map.find(k))) << "find(" << k << ")";
    EXPECT_EQ(found != tree.end(), tree.contains(k)) << "find vs contains at " << k;
    if (found != tree.end()) {
        EXPECT_EQ(found.value(), tree.get(k)) << "find vs get at " << k;
    }
}

// Every probe from below the smallest key to above the largest.
void expect_bounds_match(const Tree& tree, const Map& map) {
    for (U64 k = 0; k <= kLast + kStep; ++k) {
        expect_probe_matches(tree, map, k);
    }
    expect_no_pins(tree.store());
}

// The first key of every leaf but the leftmost one: exactly the keys a split copied up as
// separators, before anything was erased.
std::vector<U64> leaf_first_keys(Store& store, const Tree& tree) {
    std::vector<U64> firsts;
    for (bptree::PageId id = bptree::test::leftmost_leaf(store, tree); id.valid();) {
        const auto guard = store.fix(id, bptree::Mode::Read);
        const auto* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
        if (id != bptree::test::leftmost_leaf(store, tree)) {
            firsts.push_back(leaf->keys.at(0));
        }
        id = leaf->header.next_leaf;
    }
    return firsts;
}

class BTreeBounds : public ::testing::TestWithParam<MergePolicy> {};

TEST_P(BTreeBounds, MatchStdMapOnEveryProbe) {
    Store store{1};
    Tree tree = Tree::create(store, GetParam());
    Map map;
    for (U64 k = kStep; k <= kLast; k += kStep) {
        ASSERT_TRUE(tree.insert(k, k * 100));
        map.emplace(k, k * 100);
    }
    ASSERT_GE(tree.height(), 3U);
    expect_bounds_match(tree, map);
}

// Erase the first key of every leaf. The separators above them stay (they only route), so
// now they name keys that no longer exist: a probe equal to such a separator descends into
// the right leaf, whose keys are all greater, and a probe just below it lands in the left
// leaf past its last key, where lower_bound has to step into the next leaf.
TEST_P(BTreeBounds, MatchStdMapAfterSeparatorsLostTheirKeys) {
    Store store{1};
    Tree tree = Tree::create(store, GetParam());
    Map map;
    for (U64 k = kStep; k <= kLast; k += kStep) {
        ASSERT_TRUE(tree.insert(k, k * 100));
        map.emplace(k, k * 100);
    }
    for (const U64 k : leaf_first_keys(store, tree)) {
        ASSERT_TRUE(tree.erase(k)) << k;
        map.erase(k);
    }
    tree.validate();
    expect_bounds_match(tree, map);

    // A run as well: whole leaves empty, merge or are freed, depending on the policy.
    for (U64 k = 300; k <= 600; k += kStep) {
        EXPECT_EQ(tree.erase(k), map.erase(k) == 1) << k;
    }
    tree.validate();
    expect_bounds_match(tree, map);
}

TEST_P(BTreeBounds, EmptyTreeGivesEnd) {
    Store store{1};
    const Tree tree = Tree::create(store, GetParam());
    EXPECT_TRUE(tree.lower_bound(5) == tree.end());
    EXPECT_TRUE(tree.upper_bound(5) == tree.end());
    EXPECT_TRUE(tree.find(5) == tree.end());
    expect_no_pins(store);
}

INSTANTIATE_TEST_SUITE_P(Policies, BTreeBounds,
                         ::testing::Values(MergePolicy::Eager, MergePolicy::OnlyWhenEmpty),
                         [](const ::testing::TestParamInfo<MergePolicy>& param_info) {
                             return param_info.param == MergePolicy::Eager ? "Eager"
                                                                           : "OnlyWhenEmpty";
                         });

}  // namespace
