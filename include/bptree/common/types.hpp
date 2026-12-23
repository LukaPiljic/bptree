#pragma once

#include <cassert>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>

#include "assert.hpp"

namespace bptree {

// PageId layout: [ 16-bit segment | 48-bit page number ]
// An id, not a pointer: the page it names can be on disk or in memory.

// k prefix for constants (Google C++ Style Guide)

// constexpr: known at compile time and never changes
// inline: defined in a header and shared by every file that includes it

inline constexpr unsigned kSegmentBits = 16;
inline constexpr unsigned kPageNumberBits = 48;

inline constexpr std::uint64_t kPageNumberMask = (std::uint64_t{1} << kPageNumberBits) - 1;
// 0x0000FFFFFFFFFFFF: the upper 16 bits are zero

inline constexpr std::uint16_t kMaxSegment = 0xFFFF;
// the largest segment number (16 bits)

// The last page number of every segment is reserved, so all-ones is never a valid PageId.
inline constexpr std::uint64_t kMaxPageNumber = kPageNumberMask - 1;

class PageId {
   public:
    // All bits set. Page 0 of a segment stays valid: it holds the tree's meta page.
    static constexpr std::uint64_t kInvalidRaw = ~std::uint64_t{0};

    constexpr PageId() noexcept = default;  // == invalid

    constexpr explicit PageId(std::uint64_t raw) noexcept : raw_{raw} {}

    // factory function, builds an ID from its two parts
    [[nodiscard]] static constexpr PageId make(std::uint16_t segment,
                                               std::uint64_t page_number) noexcept {
        BPTREE_ASSERT(page_number <= kMaxPageNumber, "page number needs more than 48 bits");
        return PageId{(std::uint64_t{segment} << kPageNumberBits) | page_number};
    }

    [[nodiscard]] static constexpr PageId invalid() noexcept { return PageId{}; }

    // unpacking the segment, so we just shift >> 48
    [[nodiscard]] constexpr std::uint16_t segment() const noexcept {
        return static_cast<std::uint16_t>(raw_ >> kPageNumberBits);
    }

    // unpacking the page number: & keeps the lower 48 bits, so the top 16 bits are zero
    [[nodiscard]] constexpr std::uint64_t page_number() const noexcept {
        return raw_ & kPageNumberMask;
    }

    [[nodiscard]] constexpr std::uint64_t raw() const noexcept { return raw_; }

    [[nodiscard]] constexpr bool valid() const noexcept { return raw_ != kInvalidRaw; }

    friend constexpr bool operator==(const PageId&, const PageId&) noexcept = default;
    friend constexpr auto operator<=>(const PageId&, const PageId&) noexcept = default;

   private:
    // the real piece of data
    std::uint64_t raw_ = kInvalidRaw;
};

// Log sequence number, unused until there is a write-ahead log
class Lsn {
   public:
    static constexpr std::uint64_t kInvalidRaw = 0;

    constexpr Lsn() noexcept = default;

    constexpr explicit Lsn(std::uint64_t raw) noexcept : raw_{raw} {}

    [[nodiscard]] constexpr std::uint64_t raw() const noexcept { return raw_; }
    [[nodiscard]] constexpr bool valid() const noexcept { return raw_ != kInvalidRaw; }

    friend constexpr bool operator==(const Lsn&, const Lsn&) noexcept = default;
    friend constexpr auto operator<=>(const Lsn&, const Lsn&) noexcept = default;

   private:
    std::uint64_t raw_ = kInvalidRaw;
};
}  // namespace bptree

// For hash maps keyed by PageId, such as a buffer pool's page table.
template <>
struct std::hash<bptree::PageId> {
    std::size_t operator()(const bptree::PageId& id) const noexcept {
        return std::hash<std::uint64_t>{}(id.raw());
    }
};
