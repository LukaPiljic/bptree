//
// Created by luka-piljic on 16/12/2026.
//

#pragma once

#include <cstdint>

namespace bptree {

// What erase does when a node gets sparse. Chosen once in BTree::create() and stored in the
// meta page, because the invariants validate() checks depend on it.
enum class MergePolicy : std::uint8_t {
    // Textbook B+ tree: a non-root node never stays below kMinFill. It borrows from a
    // sibling (redistribution) or merges with one, and the change can propagate up to the
    // root.
    Eager = 0,

    // Free-at-empty, as in PostgreSQL's nbtree: never redistribute or merge. A node is only
    // removed when it has become completely empty, so non-root leaves keep at least 1 entry
    // and non-root inner nodes at least 1 child. Fewer page writes per erase, more sparse
    // pages (Johnson and Shasha 1993 show the space loss is small under mixed workloads).
    OnlyWhenEmpty = 1,
};

}  // namespace bptree
