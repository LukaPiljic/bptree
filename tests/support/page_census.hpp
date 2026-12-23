//
// Created by luka-piljic on 16/12/2026.
//
#pragma once

// Test and tool helper: counts the pages of a tree level by level, the pages on its free
// list, and how full its leaves are. A differential test can't see a leaked page or a leaf
// left at 1 entry (no answer changes), so tests check the census after every drain, and
// the merge policy experiment (tools/merge_policy_experiment) prints it.

#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page_guard.hpp>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace bptree::test {

struct Census {
    std::uint32_t height = 0;
    std::uint64_t keys = 0;
    std::vector<std::size_t> pages_per_level;  // [0] = leaves, [height - 1] = the root
    std::size_t free_pages = 0;
    double avg_leaf_fill = 0.0;  // keys / (leaves * leaf capacity), in [0, 1]

    [[nodiscard]] std::size_t leaves() const {
        return pages_per_level.empty() ? 0 : pages_per_level.front();
    }
    [[nodiscard]] std::size_t tree_pages() const {
        std::size_t n = 0;
        for (const std::size_t p : pages_per_level) {
            n += p;
        }
        return n;
    }
};

// Walks the tree breadth first, one level at a time, then the free list.
template <typename Tree>
[[nodiscard]] Census take_census(typename Tree::store_type& store, const Tree& tree) {
    using Key = typename Tree::key_type;
    using Value = typename Tree::mapped_type;
    Census census;
    census.height = tree.height();
    census.pages_per_level.assign(census.height, 0);

    std::vector<PageId> level{tree.root_id()};
    for (std::uint32_t l = census.height; l-- > 0;) {
        census.pages_per_level.at(l) = level.size();
        std::vector<PageId> below;
        for (const PageId id : level) {
            const auto guard = store.fix(id, Mode::Read);
            if (l == 0) {
                census.keys += as_leaf<Key, Value>(guard.bytes())->header.count;
                continue;
            }
            const auto* inner = as_inner<Key>(guard.bytes());
            for (std::size_t i = 0; i <= inner->header.count; ++i) {
                below.push_back(inner->children.at(i));
            }
        }
        level = std::move(below);
    }

    {
        const auto meta_guard = store.fix(tree.meta_id(), Mode::Read);
        for (PageId id = as_meta(meta_guard.bytes())->free_list_head; id.valid();
             ++census.free_pages) {
            const auto guard = store.fix(id, Mode::Read);
            id = as_free(guard.bytes())->next_free;
        }
    }

    const auto capacity = static_cast<double>(Tree::Leaf::kCapacity);
    census.avg_leaf_fill =
        static_cast<double>(census.keys) / (static_cast<double>(census.leaves()) * capacity);
    return census;
}

}  // namespace bptree::test
