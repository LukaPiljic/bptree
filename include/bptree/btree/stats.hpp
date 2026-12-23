//
// Created by luka-piljic on 16/12/2026.
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <ostream>
#include <vector>

namespace bptree {

// One level of the tree. Level 0 holds the leaves, level height - 1 the root.
struct LevelStats {
    std::uint64_t nodes = 0;
    std::uint64_t entries = 0;  // keys: (key, value) pairs in leaves, separators in inner nodes
    double avg_fill = 0.0;      // entries / (nodes * capacity), in [0, 1]
    double min_fill = 0.0;      // the emptiest node of the level, entries / capacity
};

// The shape of a tree: what BTree::stats() measures. The REPL prints it, the fill-factor
// experiment (bench/fill_factor) writes it as CSV, the README quotes it.
//
// Fill factor is space amplification: leaves that are 50% full use twice the pages of full
// ones, so on disk a full scan reads twice as many pages.
struct TreeStats {
    std::uint32_t height = 0;
    std::uint64_t size = 0;  // keys in the tree
    std::size_t page_size = 0;
    std::size_t leaf_capacity = 0;
    std::size_t inner_capacity = 0;
    std::vector<LevelStats> levels;  // [0] = leaves, [height - 1] = the root

    std::uint64_t leaf_count = 0;
    std::uint64_t inner_count = 0;
    std::uint64_t free_pages = 0;  // on the tree's free list
    std::uint64_t bytes_used = 0;  // every page of the tree (meta + nodes + free) * page size
    double bytes_per_key = 0.0;    // bytes_used / size, 0 for an empty tree

    [[nodiscard]] double leaf_fill() const noexcept {
        return levels.empty() ? 0.0 : levels.front().avg_fill;
    }
};

// A small table: one line of totals, then one line per level from the root down.
inline std::ostream& operator<<(std::ostream& out, const TreeStats& s) {
    const auto flags = out.flags();
    const auto precision = out.precision();
    out << "height " << s.height << ", " << s.size << " keys, " << s.leaf_count << " leaves, "
        << s.inner_count << " inner, " << s.free_pages << " free pages, " << s.bytes_used
        << " bytes (" << std::fixed << std::setprecision(1) << s.bytes_per_key << " per key), page "
        << s.page_size << " B\n";
    for (std::size_t level = s.levels.size(); level-- > 0;) {
        const LevelStats& l = s.levels.at(level);
        out << "  level " << level << (level == 0 ? " (leaves)" : "") << ": " << l.nodes
            << " nodes, " << l.entries << " entries, fill avg " << std::setprecision(1)
            << 100.0 * l.avg_fill << "% min " << 100.0 * l.min_fill << "%\n";
    }
    out.flags(flags);
    out.precision(precision);
    return out;
}

}  // namespace bptree
