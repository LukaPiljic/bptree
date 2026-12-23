//
// Created by luka-piljic on 13/12/2026.
//

#include <gtest/gtest.h>

#include <array>
#include <bptree/btree/node.hpp>
#include <cstddef>
#include <cstdint>

namespace {

using bptree::inner_layout_ok;
using bptree::InnerNode;
using bptree::leaf_layout_ok;
using bptree::LeafNode;

using Key8 = std::uint64_t;
using Key16 = std::array<char, 16>;
using Key3 = std::array<char, 3>;

using Leaf4k = LeafNode<Key8, std::uint64_t, 4096>;
using Inner4k = InnerNode<Key8, 4096>;
using Leaf128 = LeafNode<Key8, std::uint64_t, 128>;
using Inner128 = InnerNode<Key8, 128>;
using LeafK16 = LeafNode<Key16, std::uint64_t, 4096>;
using InnerK16 = InnerNode<Key16, 4096>;

// Capacities (the table)
static_assert(Leaf4k::kCapacity == 254);
static_assert(Inner4k::kCapacity == 253);
static_assert(Leaf128::kCapacity == 6);
static_assert(Inner128::kCapacity == 5);
static_assert(LeafK16::kCapacity == 169);
static_assert(InnerK16::kCapacity == 169);

// The upper bound: the count in PageHeader is 16 bits. 1 MiB pages with 8 + 8-byte entries
// are the largest that fit (65,534 entries); 2 MiB pages (131,070) do not compile, where
// they used to wrap the count and lose keys.
static_assert(LeafNode<Key8, std::uint64_t, std::size_t{1} << 20U>::kCapacity == 65'534);
static_assert(InnerNode<Key8, std::size_t{1} << 20U>::kCapacity == 65'533);

// Layout of the 4 KiB leaf
static_assert(offsetof(Leaf4k, keys) == 32);
static_assert(offsetof(Leaf4k, values) == 32 + 254 * 8);
static_assert(sizeof(Leaf4k) == 4096);

// Layout of the 4 KiB inner node (253 keys, 254 children)
static_assert(offsetof(Inner4k, keys) == 32);
static_assert(offsetof(Inner4k, children) == 32 + 253 * 8);
static_assert(sizeof(Inner4k) == 32 + 253 * 8 + 254 * 8);

// All the structural checks
static_assert(leaf_layout_ok<Key8, std::uint64_t, 4096>());
static_assert(inner_layout_ok<Key8, 4096>());
static_assert(leaf_layout_ok<Key8, std::uint64_t, 128>());
static_assert(inner_layout_ok<Key8, 128>());
static_assert(leaf_layout_ok<Key16, std::uint64_t, 4096>());
static_assert(inner_layout_ok<Key16, 4096>());
static_assert(leaf_layout_ok<Key3, std::uint64_t, 4096>());  // alignment padding, still fits
static_assert(inner_layout_ok<Key3, 4096>());

TEST(Node, InnerNodeHasOneMoreChildThanKeys) {
    EXPECT_EQ(Inner4k{}.children.size(), Inner4k::kCapacity + 1);
    EXPECT_EQ(Inner128{}.children.size(), 6U);
}

TEST(Node, MinFillIsHalfOfCapacityRoundedDown) {
    EXPECT_EQ(Leaf4k::kMinFill, 127U);
    EXPECT_EQ(Inner4k::kMinFill, 126U);
}

TEST(Node, FreshNodeHasInvalidSiblingLinksAndChildren) {
    const Leaf4k leaf{};
    EXPECT_FALSE(leaf.header.next_leaf.valid());
    const Inner4k inner{};
    EXPECT_FALSE(inner.children[0].valid());
}

}  // namespace