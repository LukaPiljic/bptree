//
// Created by luka-piljic on 15/12/2026.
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

template <std::size_t P, typename Compare = std::less<>>
using U64Tree = bptree::BTree<U64, U64, Compare, P>;

std::vector<U64> ascending(U64 n) {
    std::vector<U64> keys(n);
    std::iota(keys.begin(), keys.end(), U64{1});
    return keys;
}

std::vector<U64> descending(U64 n) {
    std::vector<U64> keys = ascending(n);
    std::ranges::reverse(keys);
    return keys;
}

std::vector<U64> shuffled(std::vector<U64> keys, std::uint32_t seed) {
    std::mt19937 rng{seed};
    std::ranges::shuffle(keys, rng);
    return keys;
}

// How often the expensive checks run: validate() is O(n), a full lookup pass too.
struct CheckEvery {
    std::size_t validate = 1;
    std::size_t lookup = 100;
};

// Every key in keys[0, count) is found with its value (key * 3).
template <typename Tree>
void expect_prefix_found(const Tree& tree, const std::vector<U64>& keys, std::size_t count) {
    for (std::size_t j = 0; j < count; ++j) {
        EXPECT_EQ(tree.get(keys.at(j)), std::optional<U64>{keys.at(j) * 3});
    }
}

template <typename Tree>
void expect_final_state(const Tree& tree, const std::vector<U64>& keys) {
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(tree.size(), keys.size());
    EXPECT_FALSE(tree.contains(0));
    EXPECT_FALSE(tree.contains(keys.size() + 1));
}

// Inserts keys in order (value = key * 3). The height may grow by at most 1 per insert,
// validate() and a lookup of every key so far run as often as `every` says.
template <std::size_t P>
void insert_all_checked(const std::vector<U64>& keys, CheckEvery every) {
    bptree::InMemoryPageStore<P> store{1};
    auto tree = U64Tree<P>::create(store);
    std::uint32_t height = tree.height();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        EXPECT_TRUE(tree.insert(keys.at(i), keys.at(i) * 3)) << "key " << keys.at(i);
        EXPECT_LE(tree.height(), height + 1) << "after key " << keys.at(i);
        height = tree.height();
        if ((i + 1) % every.validate == 0) {
            tree.validate();
            expect_no_pins(tree.store());
        }
        if ((i + 1) % every.lookup == 0) {
            expect_prefix_found(tree, keys, i + 1);
        }
    }
    expect_final_state(tree, keys);
}

TEST(BTreeInnerSplit, Ascending2000) { insert_all_checked<128>(ascending(2000), {}); }
TEST(BTreeInnerSplit, Descending2000) { insert_all_checked<128>(descending(2000), {}); }
TEST(BTreeInnerSplit, Shuffled2000) { insert_all_checked<128>(shuffled(ascending(2000), 11), {}); }

TEST(BTreeInnerSplit, Shuffled100kOn4KiBPages) {
    insert_all_checked<4096>(shuffled(ascending(100'000), 12),
                             {.validate = 1000, .lookup = 25'000});
}

std::vector<U64> inner_keys(bptree::InMemoryPageStore<128>& store, PageId id) {
    const auto guard = store.fix(id, Mode::Read);
    const auto* node = bptree::as_inner<U64>(guard.bytes());
    return {node->keys.begin(), node->keys.begin() + node->header.count};
}

// Ascending 10, 20, ...: leaves split 4 + 3 at the right edge. After 260 the root holds
//   [50 | 90 | 130 | 170 | 210] over leaves ... [210 .. 260] (full).
// 270 splits that leaf: [210 .. 240] [250 260 270], separator 250 goes to the full root.
// Overflow buffer 50 90 130 170 210 250, m = 3: [50 90 130] | 170 moves up | [210 250].
// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(BTreeInnerSplit, FirstHeightThreeTreeMatchesThePaperDrawing) {
    bptree::InMemoryPageStore<128> store{1};
    auto tree = U64Tree<128>::create(store);
    for (U64 k = 10; k <= 260; k += 10) {
        ASSERT_TRUE(tree.insert(k, k));
    }
    ASSERT_EQ(tree.height(), 2U);
    ASSERT_TRUE(tree.insert(270, 270));
    tree.validate();
    expect_no_pins(tree.store());
    ASSERT_EQ(tree.height(), 3U);

    std::array<PageId, 2> halves{};
    {
        const auto guard = store.fix(tree.root_id(), Mode::Read);
        const auto* root = bptree::as_inner<U64>(guard.bytes());
        ASSERT_EQ(root->header.count, 1U);
        EXPECT_EQ(root->keys.at(0), 170U);  // moved up: in no inner node below
        EXPECT_EQ(root->header.level, 2U);
        halves = {root->children.at(0), root->children.at(1)};
    }
    EXPECT_EQ(inner_keys(store, halves.at(0)), (std::vector<U64>{50, 90, 130}));
    EXPECT_EQ(inner_keys(store, halves.at(1)), (std::vector<U64>{210, 250}));
}

// std::array<char, 16> keys (ordered lexicographically) under std::greater<>, so both the
// key and the comparator template parameters are exercised. 128-byte pages would give an
// inner capacity of 3 (< 4), so this needs 256-byte pages.
// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(BTreeInnerSplit, CharArrayKeysWithGreater) {
    using Key = std::array<char, 16>;
    using Tree = bptree::BTree<Key, U64, std::greater<>, 256>;
    bptree::InMemoryPageStore<256> store{1};
    auto tree = Tree::create(store);

    // Hex digits, zero padded: lexicographic order equals numeric order.
    const auto make_key = [](U64 n) {
        Key key{};
        for (std::size_t i = key.size(); i-- > 0; n >>= 4U) {
            key.at(i) = "0123456789abcdef"[n & 0xFU];
        }
        return key;
    };

    const std::vector<U64> numbers = shuffled(ascending(2000), 13);
    for (const U64 n : numbers) {
        ASSERT_TRUE(tree.insert(make_key(n), n));
    }
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_GE(tree.height(), 3U);
    for (const U64 n : numbers) {
        ASSERT_EQ(tree.get(make_key(n)), std::optional<U64>{n});
    }
    EXPECT_FALSE(tree.contains(make_key(0)));

    // Under std::greater the LEFTMOST leaf holds the LARGEST key.
    PageId id = tree.root_id();
    for (std::uint32_t level = tree.height() - 1; level > 0; --level) {
        const auto guard = store.fix(id, Mode::Read);
        id = bptree::as_inner<Key>(guard.bytes())->children.at(0);
    }
    const auto guard = store.fix(id, Mode::Read);
    const Key leftmost = bptree::as_leaf<Key, U64>(guard.bytes())->keys.at(0);
    EXPECT_EQ(leftmost, make_key(2000));
}

}  // namespace