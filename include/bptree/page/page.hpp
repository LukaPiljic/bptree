//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <array>
#include <bit>
#include <bptree/common/types.hpp>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace bptree {

static_assert(std::endian::native == std::endian::little,
              "on-disk format assumes a little-endian machine");

enum class PageType : std::uint8_t { Free = 0, Meta = 1, Inner = 2, Leaf = 3 };

struct PageHeader {
    Lsn page_lsn;  // offset 0

    PageId next_leaf;  // 8

    PageId prev_leaf;  // 16

    std::uint32_t checksum = 0;  // 24

    std::uint16_t count = 0;  // 28

    PageType type = PageType::Free;  // 30

    std::uint8_t level = 0;  // 31
};

static_assert(sizeof(PageHeader) == 32);  // exactly 32 Bytes
static_assert(std::is_standard_layout_v<PageHeader>);
static_assert(std::is_trivially_copyable_v<PageHeader>);
static_assert(offsetof(PageHeader, page_lsn) == 0);
static_assert(offsetof(PageHeader, next_leaf) == 8);
static_assert(offsetof(PageHeader, prev_leaf) == 16);
static_assert(offsetof(PageHeader, checksum) == 24);
static_assert(offsetof(PageHeader, count) == 28);
static_assert(offsetof(PageHeader, type) == 30);
static_assert(offsetof(PageHeader, level) == 31);

// the page itself
template <std::size_t PageSize>
// must start at a memory adress that is a multiple of PageSize
struct alignas(PageSize) Page {
    static_assert(std::has_single_bit(PageSize), "page size must be a power of two");
    static_assert(PageSize % 64 == 0, "page size must be a multiple of the cache line");
    static_assert(PageSize >= 128, "page size must be at least 128 bytes");

    std::array<std::byte, PageSize> bytes{};  // here the actual data
};

inline constexpr std::size_t kDefaultPageSizeBytes = 4096;
using DefaultPage = Page<4096>;
}  // namespace bptree
