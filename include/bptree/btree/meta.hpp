//
// Created by luka-piljic on 15/12/2026.
//

#pragma once

#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page.hpp>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <type_traits>

namespace bptree {
// Page 0 of a tree's segment. It is the one fixed address: the root moves on every root
// split, so the tree finds it (and everything else) through this page.
inline constexpr std::uint64_t kMetaPageNumber = 0;

[[nodiscard]] constexpr PageId meta_page_id(std::uint16_t segment) noexcept {
    return PageId::make(segment, kMetaPageNumber);
}

// Packs four characters so that the bytes on disk read them in order
[[nodiscard]] constexpr std::uint32_t make_magic(char a, char b, char c, char d) noexcept {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8U) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16U) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24U);
}

inline constexpr std::uint32_t kMetaMagic = make_magic('B', 'P', 'T', 'R');
// Version 2: merge_policy took the first byte of the former reserved field. A version 1
// page has a zero there, which would read as Eager by accident, so open() rejects it instead
// (an assertion: debug builds only, until a disk-backed store brings real errors).
// split_policy later took the last reserved byte (77). No new version: a version 2 page has a
// zero there, and 0 is SplitPolicy::Half, which is exactly how such a tree was split.
inline constexpr std::uint32_t kMetaFormatVersion = 2;

// Meta page: [ header | magic | version | page/key/value size | root | free list | size |
//              height | merge policy | split policy | reserved | unused tail ]
// Not a template: it stores sizeof(Key) and sizeof(Value) as numbers, so the tree can check
// them when it opens a page it did not write.

struct MetaNode {
    PageHeader header{};  // 0   type Meta, level 0: page_lsn and checksum work as on any page

    // Identity first: a reader must find these at the same offsets in every format version.
    std::uint32_t magic = 0;           // 32  "BPTR"
    std::uint32_t format_version = 0;  // 36

    // Shape of the tree that wrote this file. Checked on open.
    std::uint32_t page_size = 0;   // 40  u32: u16 would stop at 64 KiB pages
    std::uint16_t key_size = 0;    // 44
    std::uint16_t value_size = 0;  // 46

    PageId root;             // 48  moves on every root split; this field does not
    PageId free_list_head;   // 56  first free page of the tree, invalid if none
    std::uint64_t size = 0;  // 64  number of keys

    std::uint32_t height = 0;                       // 72  1 = root is a leaf
    MergePolicy merge_policy = MergePolicy::Eager;  // 76  chosen in create(), never changes
    SplitPolicy split_policy = SplitPolicy::Half;   // 77  chosen in create(), never changes
    std::uint16_t reserved = 0;                     // 78  explicit tail padding, zero
};

static_assert(sizeof(MetaNode) == 80);
static_assert(sizeof(MetaNode) <= 128, "must fit the smallest test page");
static_assert(std::is_standard_layout_v<MetaNode>);
static_assert(std::is_trivially_copyable_v<MetaNode>);
static_assert(alignof(MetaNode) <= alignof(Page<128>));
static_assert(offsetof(MetaNode, header) == 0);
static_assert(offsetof(MetaNode, magic) == 32);
static_assert(offsetof(MetaNode, format_version) == 36);
static_assert(offsetof(MetaNode, page_size) == 40);
static_assert(offsetof(MetaNode, key_size) == 44);
static_assert(offsetof(MetaNode, value_size) == 46);
static_assert(offsetof(MetaNode, root) == 48);
static_assert(offsetof(MetaNode, free_list_head) == 56);
static_assert(offsetof(MetaNode, size) == 64);
static_assert(offsetof(MetaNode, height) == 72);
static_assert(offsetof(MetaNode, merge_policy) == 76);
static_assert(offsetof(MetaNode, split_policy) == 77);
static_assert(offsetof(MetaNode, reserved) == 78);

// Creates the meta node in the page bytes. Writes what it knows (type, magic, version, page
// size); key/value size, root and height are the tree's to fill in.
template <std::size_t PageSize>
[[nodiscard]] MetaNode* format_meta(std::span<std::byte, PageSize> bytes) noexcept {
    static_assert(sizeof(MetaNode) <= PageSize);
    detail::assert_aligned<MetaNode>(bytes.data());
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): placement-new into store-owned page bytes
    auto* meta = ::new (static_cast<void*>(bytes.data())) MetaNode{};
    meta->header.type = PageType::Meta;  // level 0 is the default
    meta->magic = kMetaMagic;
    meta->format_version = kMetaFormatVersion;
    meta->page_size = static_cast<std::uint32_t>(PageSize);
    return meta;
}

template <std::size_t PageSize>
[[nodiscard]] MetaNode* as_meta(std::span<std::byte, PageSize> bytes) noexcept {
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Meta,
                  "page is not a meta page");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<MetaNode*>(bytes.data()));
}

template <std::size_t PageSize>
[[nodiscard]] const MetaNode* as_meta(std::span<const std::byte, PageSize> bytes) noexcept {
    BPTREE_ASSERT(detail::page_type_of<PageSize>(bytes) == PageType::Meta,
                  "page is not a meta page");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the node exists, see ADR 0005
    return std::launder(reinterpret_cast<const MetaNode*>(bytes.data()));
}
}  // namespace bptree
