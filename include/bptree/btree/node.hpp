//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <array>
#include <bptree/btree/concepts.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace bptree {

// Leaf page: [ header | keys[kCapacity] | values[kCapacity] | unused tail ]
template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize>
struct LeafNode {
    static_assert(PageSize >= 128, "page size must be at least 128 bytes");
    static constexpr std::size_t kCapacity =
        (PageSize - sizeof(PageHeader)) / (sizeof(Key) + sizeof(Value));
    static_assert(kCapacity >= 4, "page too small: a node must hold at least 4 entries");
    static_assert(kCapacity <= std::numeric_limits<decltype(PageHeader::count)>::max(),
                  "page too large: the entry count must fit the 16-bit count in PageHeader");

    static constexpr std::size_t kMinRootFill = 0;

    // Minimum fill for delete. Capacity may be odd (e.g. 253 / 2 = 126): rounds down.
    // It must round DOWN, because that is why a merge always fits: a leaf that underflows
    // has kMinFill - 1 entries, a sibling that can't lend has exactly kMinFill, and
    // 2 * kMinFill - 1 <= kCapacity - 1 when kMinFill = floor(kCapacity / 2).
    static constexpr std::size_t kMinFill = kCapacity / 2;

    PageHeader header{};
    std::array<Key, kCapacity> keys{};
    std::array<Value, kCapacity> values{};
};

// Inner page: [ header | keys[kCapacity] | children[kCapacity + 1] | unused tail ]
template <FixedSizeKey Key, std::size_t PageSize>
struct InnerNode {
    static_assert(PageSize >= 128, "page size must be at least 128 bytes");
    static constexpr std::size_t kCapacity =
        (PageSize - sizeof(PageHeader) - sizeof(PageId)) / (sizeof(Key) + sizeof(PageId));
    static_assert(kCapacity >= 4, "page too small: a node must hold at least 4 entries");
    static_assert(kCapacity <= std::numeric_limits<decltype(PageHeader::count)>::max(),
                  "page too large: the key count must fit the 16-bit count in PageHeader");

    // Rounds down for the same reason as in LeafNode: an inner merge holds the underflowing
    // node's kMinFill - 1 keys, the pulled-down separator and the sibling's kMinFill keys,
    // 2 * kMinFill <= kCapacity.
    static constexpr std::size_t kMinFill = kCapacity / 2;

    static constexpr std::size_t kMinRootFill = 1;

    PageHeader header{};
    std::array<Key, kCapacity> keys{};
    std::array<PageId, kCapacity + 1> children{};
};

// Free page: [ header | next_free | unused tail ]
// A page the tree no longer uses. Free pages form a singly linked list whose head is in the
// meta page (MetaNode::free_list_head); next_free links to the next one, invalid at the end.
// An explicit field instead of reusing header.next_leaf: a free page is not a leaf, and a
// stale leaf pointer into a free page should never look like a valid chain link.
// Not a template: a free page has the same layout for every key, value and page size.
struct FreeNode {
    PageHeader header{};  // type Free, count 0, level 0
    PageId next_free;     // 32
};

static_assert(sizeof(FreeNode) == 40);
static_assert(std::is_standard_layout_v<FreeNode>);
static_assert(std::is_trivially_copyable_v<FreeNode>);
static_assert(offsetof(FreeNode, next_free) == sizeof(PageHeader));

// The checks that need the finished struct. Use as: static_assert(leaf_layout_ok<K, V, P>());
template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize>
constexpr bool leaf_layout_ok() {
    using Node = LeafNode<Key, Value, PageSize>;
    return sizeof(Node) <= PageSize                                  // fits in the page
           && PageSize - sizeof(Node) < sizeof(Key) + sizeof(Value)  // capacity is maximal
           && std::is_standard_layout_v<Node> && std::is_trivially_copyable_v<Node> &&
           alignof(Node) <= alignof(Page<PageSize>) && offsetof(Node, header) == 0;
}

template <FixedSizeKey Key, std::size_t PageSize>
constexpr bool inner_layout_ok() {
    using Node = InnerNode<Key, PageSize>;
    return sizeof(Node) <= PageSize && PageSize - sizeof(Node) < sizeof(Key) + sizeof(PageId) &&
           std::is_standard_layout_v<Node> && std::is_trivially_copyable_v<Node> &&
           alignof(Node) <= alignof(Page<PageSize>) && offsetof(Node, header) == 0;
}

}  // namespace bptree