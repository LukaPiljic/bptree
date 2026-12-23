//
// Created by luka-piljic on 15/12/2026.
//
#pragma once

// Test helper: all entries of a tree in key order, read by walking the leaf chain directly,
// without the iterators, so a test can check them against an independent walk.

#include <bptree/btree/node_view.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page_guard.hpp>
#include <cstdint>
#include <utility>
#include <vector>

namespace bptree::test {

// The leftmost leaf: from the root, follow children[0] down height - 1 levels.
// Takes the store separately because Tree::store() is const and fixing a page is not.
template <typename Tree>
[[nodiscard]] PageId leftmost_leaf(typename Tree::store_type& store, const Tree& tree) {
    using Key = typename Tree::key_type;
    PageId id = tree.root_id();
    for (std::uint32_t level = tree.height() - 1; level > 0; --level) {
        const auto guard = store.fix(id, Mode::Read);
        id = as_inner<Key>(guard.bytes())->children.at(0);
    }
    return id;
}

// Every (key, value) pair, left to right along next_leaf.
template <typename Tree>
[[nodiscard]] std::vector<std::pair<typename Tree::key_type, typename Tree::mapped_type>>
collect_entries(typename Tree::store_type& store, const Tree& tree) {
    using Key = typename Tree::key_type;
    using Value = typename Tree::mapped_type;
    std::vector<std::pair<Key, Value>> entries;
    entries.reserve(tree.size());
    for (PageId id = leftmost_leaf(store, tree); id.valid();) {
        const auto guard = store.fix(id, Mode::Read);
        const auto* leaf = as_leaf<Key, Value>(guard.bytes());
        for (std::size_t i = 0; i < leaf->header.count; ++i) {
            entries.emplace_back(leaf->keys.at(i), leaf->values.at(i));
        }
        id = leaf->header.next_leaf;
    }
    return entries;
}

}  // namespace bptree::test