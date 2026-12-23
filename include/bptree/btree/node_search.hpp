//
// Created by luka-piljic on 15/12/2026.
//

#pragma once

#include <algorithm>
#include <bptree/btree/concepts.hpp>
#include <bptree/btree/node.hpp>
#include <bptree/common/assert.hpp>
#include <cstddef>
#include <functional>
#include <span>

namespace bptree {

template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize,
          typename Compare = std::less<Key>>

[[nodiscard]] std::size_t lower_bound_slot(const LeafNode<Key, Value, PageSize>& leaf,
                                           const Key& key, Compare comp = {}) {
    BPTREE_ASSERT(leaf.header.count <= (LeafNode<Key, Value, PageSize>::kCapacity),
                  "leaf count exceeds capacity");
    const std::span<const Key> used{leaf.keys.data(), leaf.header.count};
    // this actually does the binary search with the comparator
    const auto it = std::ranges::lower_bound(used, key, comp);
    return static_cast<std::size_t>(it - used.begin());
}

// The first slot whose key is greater than `key`, in [0, count]: the leaf half of
// upper_bound.
template <FixedSizeKey Key, FixedSizeValue Value, std::size_t PageSize,
          typename Compare = std::less<Key>>
[[nodiscard]] std::size_t upper_bound_slot(const LeafNode<Key, Value, PageSize>& leaf,
                                           const Key& key, Compare comp = {}) {
    BPTREE_ASSERT(leaf.header.count <= (LeafNode<Key, Value, PageSize>::kCapacity),
                  "leaf count exceeds capacity");
    const std::span<const Key> used{leaf.keys.data(), leaf.header.count};
    const auto it = std::ranges::upper_bound(used, key, comp);
    return static_cast<std::size_t>(it - used.begin());
}

// Inner node: index of the child to follow, in [0, count].
// Separator rule: child i holds keys k with sep[i-1] <= k < sep[i]; a key equal to a
// separator goes RIGHT. This must match the leaf split: the separator copied up is the first
// key of the new right leaf.
template <FixedSizeKey Key, std::size_t PageSize, typename Compare = std::less<Key>>
[[nodiscard]] std::size_t child_slot(const InnerNode<Key, PageSize>& inner, const Key& key,
                                     Compare comp = {}) {
    BPTREE_ASSERT(inner.header.count <= (InnerNode<Key, PageSize>::kCapacity),
                  "inner node count exceeds capacity");

    const std::span<const Key> used{inner.keys.data(), inner.header.count};
    const auto it = std::ranges::upper_bound(used, key, comp);
    return static_cast<std::size_t>(it - used.begin());
}

}  // namespace bptree