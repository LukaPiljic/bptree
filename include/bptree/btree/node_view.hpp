//
// Created by luka-piljic on 15/12/2026.
//

#pragma once

#include <bit>
#include <bptree/btree/concepts.hpp>
#include <bptree/btree/node.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/page/page.hpp>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>

namespace bptree {
namespace detail {
// reads the page-type byte straight out of the raw pagge
// assumes the node's PageHeader sits at offset 0 of the page
template <std::size_t PageSize>
[[nodiscard]] PageType page_type_of(std::span<const std::byte, PageSize> bytes) noexcept {
    return static_cast<PageType>(std::to_integer<std::uint8_t>(bytes[offsetof(PageHeader, type)]));
}

template <typename Node>
void assert_aligned(const void* where) noexcept {
    BPTREE_ASSERT(std::bit_cast<std::uintptr_t>(where) % alignof(Node) == 0,
                  "page bytes are misaligned for this node type");
}
}  // namespace detail

// Creates a leaf in the page bytes with placement-new and returns the pointer new gave us.
template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize>
[[nodiscard]] LeafNode<Key, Value, PageSize>* format_leaf(
    std::span<std::byte, PageSize> bytes) noexcept {
    using Node = LeafNode<Key, Value, PageSize>;
    static_assert(leaf_layout_ok<Key, Value, PageSize>());
    detail::assert_aligned<Node>(bytes.data());
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): placement-new into store-owned page bytes
    Node* node = ::new (static_cast<void*>(bytes.data())) Node{};  // value-init: zeroed + defaults
    node->header.type = PageType::Leaf;                            // level 0, count 0 are defaults
    return node;
}

template <FixedSizeKey Key, std::size_t PageSize>
[[nodiscard]] InnerNode<Key, PageSize>* format_inner(std::span<std::byte, PageSize> bytes,
                                                     std::uint8_t level) noexcept {
    using Node = InnerNode<Key, PageSize>;
    static_assert(inner_layout_ok<Key, PageSize>());
    BPTREE_ASSERT(level >= 1, "an inner node has level >= 1 (leaves are level 0)");
    detail::assert_aligned<Node>(bytes.data());
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): placement-new into store-owned page memory
    Node* node = ::new (static_cast<void*>(bytes.data())) Node{};
    node->header.type = PageType::Inner;
    node->header.level = level;
    return node;
}

// Turns a page into a free page. Only the first sizeof(FreeNode) bytes are written; whatever
// the caller left in the rest of the page stays (the tree fills it with a debug pattern).
template <std::size_t PageSize>
[[nodiscard]] FreeNode* format_free(std::span<std::byte, PageSize> bytes) noexcept {
    static_assert(sizeof(FreeNode) <= PageSize);
    detail::assert_aligned<FreeNode>(bytes.data());
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): placement-new into store-owned page bytes
    auto* node = ::new (static_cast<void*>(bytes.data())) FreeNode{};
    node->header.type = PageType::Free;  // already the default (0); written for the reader
    return node;
}

template <std::size_t PageSize>
[[nodiscard]] FreeNode* as_free(std::span<std::byte, PageSize> bytes) noexcept {
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Free,
                  "page is not a free page");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<FreeNode*>(bytes.data()));
}

template <std::size_t PageSize>
[[nodiscard]] const FreeNode* as_free(std::span<const std::byte, PageSize> bytes) noexcept {
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Free,
                  "page is not a free page");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<const FreeNode*>(bytes.data()));
}

template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize>
[[nodiscard]] LeafNode<Key, Value, PageSize>* as_leaf(
    std::span<std::byte, PageSize> bytes) noexcept {
    using Node = LeafNode<Key, Value, PageSize>;
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Leaf, "page is not a leaf");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<Node*>(bytes.data()));
}

template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize>
[[nodiscard]] const LeafNode<Key, Value, PageSize>* as_leaf(
    std::span<const std::byte, PageSize> bytes) noexcept {
    using Node = LeafNode<Key, Value, PageSize>;
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Leaf, "page is not a leaf");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<const Node*>(bytes.data()));
}

template <FixedSizeKey Key, std::size_t PageSize>
[[nodiscard]] InnerNode<Key, PageSize>* as_inner(std::span<std::byte, PageSize> bytes) noexcept {
    using Node = InnerNode<Key, PageSize>;
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Inner,
                  "page is not an inner node");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<Node*>(bytes.data()));
}

template <FixedSizeKey Key, std::size_t PageSize>
[[nodiscard]] const InnerNode<Key, PageSize>* as_inner(
    std::span<const std::byte, PageSize> bytes) noexcept {
    using Node = InnerNode<Key, PageSize>;
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Inner,
                  "page is not an inner node");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<const Node*>(bytes.data()));
}

}  // namespace bptree
