//
// Created by luka-piljic on 15/12/2026.
//

#pragma once

// A small tree written page by page, for tests that must not depend on insert or splits.

#include <bptree/btree/btree.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <vector>

namespace hand_built {

using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6, inner capacity 5
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
using Leaf = Tree::Leaf;

// Every key the hand-built tree holds. The value of key k is k * 100.
inline const std::vector<U64> kPresent{10, 20, 30, 40, 50, 55, 60, 70, 80};

// The pages of the tree, so tests can break one of them on purpose.
struct Pages {
    bptree::PageId root;
    bptree::PageId a;
    bptree::PageId b;
    bptree::PageId c;
};

inline void fill(Leaf& leaf, std::initializer_list<U64> keys) {
    std::size_t i = 0;
    for (const U64 k : keys) {
        leaf.keys.at(i) = k;
        leaf.values.at(i) = k * 100;
        ++i;
    }
    leaf.header.count = static_cast<std::uint16_t>(i);
}

// Builds, by hand, a valid height-2 tree in an empty 128-byte store:
//
//                 root (inner, level 1): [ 40 | 60 ]
//                 /           |              |
//   leaf A: 10 20 30    leaf B: 40 50 55    leaf C: 60 70 80
//
// Separators are copies of the first key of the right leaf. Every leaf holds 3 keys, the
// minimum fill of a non-root leaf on 128-byte pages, so validate() accepts it.
inline Pages build(Store& store) {
    using bptree::Mode;
    // create() writes the meta page (page 0) and an empty root leaf; reuse that leaf as A.
    const bptree::PageId leaf_a = Tree::create(store).root_id();

    auto a_guard = store.fix(leaf_a, Mode::Write);
    auto b_guard = store.allocate();
    auto c_guard = store.allocate();
    auto root_guard = store.allocate();

    Leaf* a = bptree::as_leaf<U64, U64>(a_guard.writable_bytes());
    Leaf* b = bptree::format_leaf<U64, U64>(b_guard.writable_bytes());
    Leaf* c = bptree::format_leaf<U64, U64>(c_guard.writable_bytes());
    fill(*a, {10, 20, 30});
    fill(*b, {40, 50, 55});
    fill(*c, {60, 70, 80});
    a->header.next_leaf = b_guard.id();
    b->header.prev_leaf = a_guard.id();
    b->header.next_leaf = c_guard.id();
    c->header.prev_leaf = b_guard.id();

    Tree::Inner* root = bptree::format_inner<U64>(root_guard.writable_bytes(), 1);
    root->keys.at(0) = 40;
    root->keys.at(1) = 60;
    root->children.at(0) = a_guard.id();
    root->children.at(1) = b_guard.id();
    root->children.at(2) = c_guard.id();
    root->header.count = 2;

    auto meta_guard = store.fix(bptree::meta_page_id(store.segment()), Mode::Write);
    bptree::MetaNode* meta = bptree::as_meta(meta_guard.writable_bytes());
    meta->root = root_guard.id();
    meta->height = 2;
    meta->size = kPresent.size();

    return {root_guard.id(), a_guard.id(), b_guard.id(), c_guard.id()};
}

}  // namespace hand_built