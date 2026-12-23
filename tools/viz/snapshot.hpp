//
// Created by luka-piljic on 17/12/2026.
//

#pragma once

// A snapshot is every page a viewer should see at one moment, read straight from the bytes of
// an in-memory store. It is the frame the browser draws after each trace event.
//
// It reads bytes (InMemoryPageStore::peek), not the BTree API: in the middle of a split the
// tree is briefly not a valid B+ tree (a new right half that no parent points at yet), and
// that in-between state is exactly what is worth seeing.

#include <bptree/btree/concepts.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/btree/walk.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <bptree/page/page.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace bptree::viz {

// Page ids are the 48-bit page number only (the segment is always the same), so they fit
// exactly in a JavaScript number (a double, exact up to 2^53). Keys are limited to 0..9999 by
// the session, far below that bound, but uint64 keys in general would not survive JSON.parse.
struct PageView {
    std::uint64_t id = 0;
    std::uint16_t level = 0;
    std::vector<std::uint64_t> keys;
    std::vector<std::uint64_t> children;  // inner pages only
    std::optional<std::uint64_t> next;    // leaves only, empty when invalid
    std::optional<std::uint64_t> prev;

    friend bool operator==(const PageView&, const PageView&) = default;
};

struct Snapshot {
    std::uint64_t root = 0;
    std::uint16_t height = 0;
    std::uint64_t size = 0;
    std::size_t leaf_capacity = 0;
    std::size_t inner_capacity = 0;
    std::vector<PageView> pages;  // the tree from the root level by level, then orphans

    [[nodiscard]] const PageView* find(std::uint64_t id) const {
        for (const PageView& p : pages) {
            if (p.id == id) {
                return &p;
            }
        }
        return nullptr;
    }

    friend bool operator==(const Snapshot&, const Snapshot&) = default;
};

namespace detail {

inline std::optional<std::uint64_t> link(PageId id) {
    return id.valid() ? std::optional<std::uint64_t>{id.page_number()} : std::nullopt;
}

template <std::unsigned_integral Key, class Value, std::size_t PageSize>
PageView view_of(PageId id, std::span<const std::byte, PageSize> bytes) {
    PageView view;
    view.id = id.page_number();
    if (bptree::detail::page_type_of<PageSize>(bytes) == PageType::Inner) {
        const auto* inner = as_inner<Key>(bytes);
        view.level = inner->header.level;
        for (std::size_t i = 0; i < inner->header.count; ++i) {
            view.keys.push_back(inner->keys.at(i));
        }
        for (std::size_t i = 0; i <= inner->header.count; ++i) {
            view.children.push_back(inner->children.at(i).page_number());
        }
    } else {
        const auto* leaf = as_leaf<Key, Value>(bytes);
        view.level = 0;
        for (std::size_t i = 0; i < leaf->header.count; ++i) {
            view.keys.push_back(leaf->keys.at(i));
        }
        view.next = link(leaf->header.next_leaf);
        view.prev = link(leaf->header.prev_leaf);
    }
    return view;
}

}  // namespace detail

// Every page a viewer should see right now:
//   1. the pages reachable from the root through children, level by level;
//   2. the subtrees of the pages in `extra` that step 1 did not reach. That is how the new
//      right half of an inner split shows up (with its children) before its parent points at
//      it. Pages in `extra` that are free or invalid are skipped;
//   3. leaves reached only through the leaf chain from the leftmost leaf: the new right half
//      of a leaf split is linked into the chain before its parent knows it.
// Safe to call in the middle of an operation: freed pages are skipped, nothing is fixed.
template <std::unsigned_integral Key, class Value, std::size_t PageSize>
[[nodiscard]] Snapshot take_snapshot(const InMemoryPageStore<PageSize>& store, PageId meta_id,
                                     std::span<const PageId> extra = {}) {
    using Leaf = LeafNode<Key, Value, PageSize>;
    using Inner = InnerNode<Key, PageSize>;
    const MetaNode& meta = *as_meta(store.peek(meta_id));

    Snapshot snap;
    snap.root = meta.root.page_number();
    snap.height = static_cast<std::uint16_t>(meta.height);
    snap.size = meta.size;
    snap.leaf_capacity = Leaf::kCapacity;
    snap.inner_capacity = Inner::kCapacity;

    std::set<std::uint64_t> seen;
    std::optional<PageId> leftmost_leaf;
    const auto peek = [&store](PageId id, auto&& use) { use(store.peek(id)); };
    const auto add = [&](PageId id, std::span<const std::byte, PageSize> bytes) {
        if (!seen.insert(id.page_number()).second) {
            return;
        }
        snap.pages.push_back(detail::view_of<Key, Value, PageSize>(id, bytes));
        if (!leftmost_leaf && snap.pages.back().level == 0) {
            leftmost_leaf = id;
        }
    };

    for_each_reachable_page<Key, PageSize>(meta.root, peek, add);
    for (const PageId id : extra) {
        if (id.valid() && !seen.contains(id.page_number())) {
            for_each_reachable_page<Key, PageSize>(id, peek, add);
        }
    }
    if (leftmost_leaf) {
        for (PageId id = *leftmost_leaf; id.valid();) {
            const auto bytes = store.peek(id);
            if (bptree::detail::page_type_of<PageSize>(bytes) != PageType::Leaf) {
                break;
            }
            add(id, bytes);
            id = as_leaf<Key, Value>(bytes)->header.next_leaf;
        }
    }
    return snap;
}

}  // namespace bptree::viz
