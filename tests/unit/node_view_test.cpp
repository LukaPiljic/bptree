//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace {
using bptree::Mode;
using bptree::PageId;
using bptree::PageType;
using U64 = std::uint64_t;

template <std::size_t P>
void expect_fresh_leaf(const bptree::LeafNode<U64, U64, P>& leaf) {
    EXPECT_EQ(leaf.header.type, PageType::Leaf);
    EXPECT_EQ(leaf.header.level, 0U);
    EXPECT_EQ(leaf.header.count, 0U);
    EXPECT_FALSE(leaf.header.next_leaf.valid());
    EXPECT_FALSE(leaf.header.prev_leaf.valid());
}

template <std::size_t P>
void fill_leaf(bptree::LeafNode<U64, U64, P>& leaf) {
    using Node = bptree::LeafNode<U64, U64, P>;
    for (std::size_t i = 0; i < Node::kCapacity; ++i) {
        leaf.keys.at(i) = i * 3 + 1;
        leaf.values.at(i) = i * 7 + 5;
    }
    leaf.header.count = static_cast<std::uint16_t>(Node::kCapacity);
}

template <std::size_t P>
void expect_filled_leaf(const bptree::LeafNode<U64, U64, P>& leaf) {
    using Node = bptree::LeafNode<U64, U64, P>;
    ASSERT_EQ(leaf.header.count, Node::kCapacity);
    for (std::size_t i = 0; i < Node::kCapacity; ++i) {
        EXPECT_EQ(leaf.keys.at(i), i * 3 + 1);
        EXPECT_EQ(leaf.values.at(i), i * 7 + 5);
    }
}

template <std::size_t P>
void check_leaf_round_trip() {
    auto page = std::make_unique<bptree::Page<P>>();
    const std::span<std::byte, P> bytes{page->bytes};
    {
        auto* leaf = bptree::format_leaf<U64, U64>(bytes);
        expect_fresh_leaf<P>(*leaf);
        fill_leaf<P>(*leaf);
    }  // the pointer is dropped: all we keep is the page bytes
    expect_filled_leaf<P>(*bptree::as_leaf<U64, U64>(std::span<const std::byte, P>{bytes}));
}

template <std::size_t P>
void fill_inner(bptree::InnerNode<U64, P>& inner) {
    using Node = bptree::InnerNode<U64, P>;
    for (std::size_t i = 0; i < Node::kCapacity; ++i) {
        inner.keys.at(i) = i * 10;
    }
    for (std::size_t i = 0; i < Node::kCapacity + 1; ++i) {
        inner.children.at(i) = PageId::make(0, i + 1);
    }
    inner.header.count = static_cast<std::uint16_t>(Node::kCapacity);
}

template <std::size_t P>
void expect_filled_inner(const bptree::InnerNode<U64, P>& inner) {
    using Node = bptree::InnerNode<U64, P>;
    for (std::size_t i = 0; i < Node::kCapacity; ++i) {
        EXPECT_EQ(inner.keys.at(i), i * 10);
    }
    for (std::size_t i = 0; i < Node::kCapacity + 1; ++i) {
        EXPECT_EQ(inner.children.at(i), PageId::make(0, i + 1));
    }
}

template <std::size_t P>
void check_inner_round_trip() {
    auto page = std::make_unique<bptree::Page<P>>();
    const std::span<std::byte, P> bytes{page->bytes};
    {
        auto* inner = bptree::format_inner<U64>(bytes, 2);
        EXPECT_EQ(inner->header.type, PageType::Inner);
        EXPECT_EQ(inner->header.level, 2U);
        fill_inner<P>(*inner);
    }
    expect_filled_inner<P>(*bptree::as_inner<U64>(std::span<const std::byte, P>{bytes}));
}

TEST(NodeView, LeafRoundTrip4k) { check_leaf_round_trip<4096>(); }
TEST(NodeView, LeafRoundTrip128) { check_leaf_round_trip<128>(); }
TEST(NodeView, InnerRoundTrip4k) { check_inner_round_trip<4096>(); }
TEST(NodeView, InnerRoundTrip128) { check_inner_round_trip<128>(); }

TEST(NodeView, SurvivesGuardGoingOutOfScopeAndFixingAgain) {
    bptree::InMemoryPageStore<4096> store{0};
    PageId id;
    {
        auto guard = store.allocate();
        id = guard.id();
        auto* leaf = bptree::format_leaf<U64, U64>(guard.writable_bytes());
        leaf->keys.at(0) = 42;
        leaf->values.at(0) = 4242;
        leaf->header.count = 1;
    }
    auto guard = store.fix(id, Mode::Read);
    const auto* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
    EXPECT_EQ(leaf->keys.at(0), 42U);
    EXPECT_EQ(leaf->values.at(0), 4242U);
}

TEST(NodeViewDeathTest, ViewingALeafAsAnInnerNodeAsserts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    auto page = std::make_unique<bptree::Page<4096>>();
    const std::span<std::byte, 4096> bytes{page->bytes};
    (void)bptree::format_leaf<U64, U64>(bytes);
    EXPECT_DEATH((void)bptree::as_inner<U64>(bytes), "not an inner node");
#endif
}
}  // namespace
