//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <bptree/common/types.hpp>
#include <bptree/page/page_guard.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>

namespace bptree {
// What the B+ tree needs from its storage. Today the answer is InMemoryPageStore; a
// buffer manager over a page file can take its place without touching the tree.

template <typename S, std::size_t PageSize>
concept PageStoreFor = requires(S& store, const S& const_store, PageId id, Mode mode) {
    typename S::Guard;                  // the guard type it hands out
    requires S::kPageSize == PageSize;  // same page size as the tree
    { store.fix(id, mode) } -> std::same_as<typename S::Guard>;
    { store.allocate() } -> std::same_as<typename S::Guard>;   // new page, fixed in Write mode
    { store.free(id) };                                        // compiles; return type is free
    { const_store.segment() } -> std::same_as<std::uint16_t>;  // the segment of every page id
};
}  // namespace bptree
