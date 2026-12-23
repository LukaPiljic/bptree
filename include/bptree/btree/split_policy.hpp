//
// Created by luka-piljic on 16/12/2026.
//

#pragma once

#include <cstddef>
#include <cstdint>

namespace bptree {

// How a full leaf splits. Chosen once in BTree::create() and stored in the meta page, because
// validate() depends on it (an uneven split leaves the rightmost leaf below the minimum).
// Inner nodes always split 50/50.
enum class SplitPolicy : std::uint8_t {
    // Textbook: the overflowing entries split into two halves. Random inserts then leave the
    // leaves about ln 2 = 69% full (Yao 1978), ascending inserts leave every left half at
    // 50% forever. The value 0 is what meta pages of format version 2 had in that byte
    // (reserved, zero), so trees written before this policy existed read back as Half, which is
    // what they did.
    Half = 0,

    // When the leaf that splits is the rightmost leaf of the tree and the new key goes past
    // its last slot (an append, as with auto-increment IDs or timestamps), the left leaf keeps
    // kRightmostSplitFillPercent of the entries instead of half. Ascending inserts then fill
    // leaves to about that percentage. Every other split is still 50/50. The same idea as
    // PostgreSQL's nbtree rightmost split (leaf fillfactor 90 by default) and SQLite's
    // balance_quick (which starts a new page with just the new entry).
    RightmostAppend = 1,
};

// 90, as PostgreSQL's default leaf fillfactor: full enough that an append-only tree uses
// about 1.1 pages per page of data, with 10% left for the occasional update or late insert
// into an old leaf, so the next such insert does not split it at once.
inline constexpr std::size_t kRightmostSplitFillPercent = 90;

}  // namespace bptree
