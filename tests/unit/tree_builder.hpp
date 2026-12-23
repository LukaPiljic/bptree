//
// Created by luka-piljic on 16/12/2026.
//

#pragma once

// Builds a tree of an exact shape page by page, so rebalancing tests can start from the
// sibling counts they need instead of hoping an insert order produces them. Every separator
// is the first key of the subtree to its right, as a split would have made it.

#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace tree_builder {

using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6, inner capacity 5
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
using Keys = std::vector<U64>;

// The value stored for key k, so tests can check that values moved with their keys.
constexpr U64 value_of(U64 k) noexcept { return k * 100; }

struct Built {
    bptree::PageId id;
    U64 first_key;  // smallest key in the subtree: the separator to its left
};

class Builder {
   public:
    explicit Builder(Store& store) : store_{&store} {}

    // Leaves in key order; links each new leaf after the previous one in the chain.
    Built leaf(const Keys& keys) {
        BPTREE_ASSERT(!keys.empty() && keys.size() <= Tree::Leaf::kCapacity, "leaf size");
        auto guard = store_->allocate();
        Tree::Leaf* leaf = bptree::format_leaf<U64, U64>(guard.writable_bytes());
        for (std::size_t i = 0; i < keys.size(); ++i) {
            leaf->keys.at(i) = keys.at(i);
            leaf->values.at(i) = value_of(keys.at(i));
        }
        leaf->header.count = static_cast<std::uint16_t>(keys.size());
        leaf->header.prev_leaf = last_leaf_;
        if (last_leaf_.valid()) {
            auto prev = store_->fix(last_leaf_, bptree::Mode::Write);
            bptree::as_leaf<U64, U64>(prev.writable_bytes())->header.next_leaf = guard.id();
        }
        last_leaf_ = guard.id();
        key_count_ += keys.size();
        return {guard.id(), keys.front()};
    }

    Built inner(const std::vector<Built>& children, std::uint8_t level) {
        BPTREE_ASSERT(children.size() >= 2 && children.size() <= Tree::Inner::kCapacity + 1,
                      "inner size");
        auto guard = store_->allocate();
        Tree::Inner* node = bptree::format_inner<U64>(guard.writable_bytes(), level);
        for (std::size_t i = 0; i < children.size(); ++i) {
            node->children.at(i) = children.at(i).id;
            if (i > 0) {
                node->keys.at(i - 1) = children.at(i).first_key;
            }
        }
        node->header.count = static_cast<std::uint16_t>(children.size() - 1);
        return {guard.id(), children.front().first_key};
    }

    [[nodiscard]] std::uint64_t key_count() const noexcept { return key_count_; }

   private:
    Store* store_;
    bptree::PageId last_leaf_;
    std::uint64_t key_count_ = 0;
};

// Points the meta page at `root`. The empty root leaf that create() made is left over, so
// it goes on the tree's free list: page accounting in validate() stays balanced.
inline void finish(Store& store, const Built& root, std::uint32_t height, std::uint64_t size,
                   bptree::PageId spare) {
    {
        auto guard = store.fix(spare, bptree::Mode::Write);
        (void)bptree::format_free(guard.writable_bytes());
    }
    auto meta_guard = store.fix(bptree::meta_page_id(store.segment()), bptree::Mode::Write);
    bptree::MetaNode* meta = bptree::as_meta(meta_guard.writable_bytes());
    meta->root = root.id;
    meta->height = height;
    meta->size = size;
    meta->free_list_head = spare;
}

// Height 2: a root over the given leaves.
inline Tree build(Store& store, const std::vector<Keys>& leaves,
                  bptree::MergePolicy policy = bptree::MergePolicy::Eager) {
    const bptree::PageId spare = Tree::create(store, policy).root_id();
    Builder b{store};
    std::vector<Built> children;
    for (const Keys& keys : leaves) {
        children.push_back(b.leaf(keys));
    }
    finish(store, b.inner(children, 1), 2, b.key_count(), spare);
    return Tree::open(store);
}

// Height 3: a root over inner nodes, each over the given leaves.
inline Tree build(Store& store, const std::vector<std::vector<Keys>>& groups,
                  bptree::MergePolicy policy = bptree::MergePolicy::Eager) {
    const bptree::PageId spare = Tree::create(store, policy).root_id();
    Builder b{store};
    std::vector<Built> inners;
    for (const auto& group : groups) {
        std::vector<Built> leaves;
        for (const Keys& keys : group) {
            leaves.push_back(b.leaf(keys));
        }
        inners.push_back(b.inner(leaves, 1));
    }
    finish(store, b.inner(inners, 2), 3, b.key_count(), spare);
    return Tree::open(store);
}

// The keys of every leaf, left to right along the chain, and the root's separators.
inline std::vector<Keys> leaves_of(Store& store, const Tree& tree) {
    bptree::PageId id = tree.root_id();
    for (std::uint32_t level = tree.height() - 1; level > 0; --level) {
        auto guard = store.fix(id, bptree::Mode::Read);
        id = bptree::as_inner<U64>(guard.bytes())->children.at(0);
    }
    std::vector<Keys> out;
    while (id.valid()) {
        auto guard = store.fix(id, bptree::Mode::Read);
        const Tree::Leaf* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
        out.emplace_back(leaf->keys.begin(), leaf->keys.begin() + leaf->header.count);
        id = leaf->header.next_leaf;
    }
    return out;
}

inline std::vector<bptree::PageId> children_of(Store& store, bptree::PageId inner) {
    auto guard = store.fix(inner, bptree::Mode::Read);
    const Tree::Inner* node = bptree::as_inner<U64>(guard.bytes());
    return {node->children.begin(), node->children.begin() + node->header.count + 1};
}

inline bptree::PageId free_list_head(Store& store) {
    auto guard = store.fix(bptree::meta_page_id(store.segment()), bptree::Mode::Read);
    return bptree::as_meta(guard.bytes())->free_list_head;
}

// Number of pages on the tree's free list.
inline std::size_t free_list_length(Store& store) {
    std::size_t n = 0;
    for (bptree::PageId id = free_list_head(store); id.valid(); ++n) {
        auto guard = store.fix(id, bptree::Mode::Read);
        id = bptree::as_free(guard.bytes())->next_free;
    }
    return n;
}

inline Keys separators_of(Store& store, bptree::PageId inner) {
    auto guard = store.fix(inner, bptree::Mode::Read);
    const Tree::Inner* node = bptree::as_inner<U64>(guard.bytes());
    return {node->keys.begin(), node->keys.begin() + node->header.count};
}

}  // namespace tree_builder