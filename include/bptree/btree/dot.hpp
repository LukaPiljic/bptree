//
// Created by luka-piljic on 15/12/2026.
//

#pragma once

// Graphviz output for a B+ tree: one box per page, an edge per child slot, the leaf chain
// as dashed edges, all leaves on one rank. Render with:  dot -Tsvg tree.dot -o tree.svg

#include <array>
#include <bptree/btree/node_view.hpp>
#include <bptree/btree/walk.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page_guard.hpp>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace bptree {
namespace dot_detail {

template <typename T>
struct is_char_array : std::false_type {};
template <std::size_t N>
struct is_char_array<std::array<char, N>> : std::true_type {};

// Graphviz HTML-like labels are XML: escape the five special characters.
inline std::string escape_html(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\'':
                out += "&#39;";
                break;
            default:
                out += c;
        }
    }
    return out;
}

// Numbers print as numbers, char arrays as text (up to the first NUL), anything else as
// "?": the tree only requires trivially copyable keys, not printable ones.
template <typename Key>
std::string key_text(const Key& key) {
    if constexpr (std::is_arithmetic_v<Key>) {
        std::ostringstream out;
        out << +key;  // unary + prints char-sized integers as numbers
        return out.str();
    } else if constexpr (is_char_array<Key>::value) {
        std::string text;
        for (const char c : key) {
            if (c == '\0') {
                break;
            }
            text += c;
        }
        return escape_html(text);
    } else {
        return "?";
    }
}

inline std::string node_name(PageId id) { return "p" + std::to_string(id.page_number()); }

// The start of a node's HTML table: a small title row spanning `columns` cells.
inline void open_table(std::ostream& out, const std::string& name, const char* color,
                       std::size_t columns, const std::string& title) {
    out << "  " << name << R"( [label=<<TABLE BORDER="0" CELLBORDER="1" CELLSPACING="0" BGCOLOR=")"
        << color << R"("><TR><TD COLSPAN=")" << columns << R"("><FONT POINT-SIZE="9">)" << title
        << "</FONT></TD></TR><TR>";
}

inline void close_table(std::ostream& out) { out << "</TR></TABLE>>];\n"; }

// A leaf: one cell per key, and a dashed edge along next_leaf.
template <typename Tree, typename Leaf>
void write_leaf(std::ostream& out, PageId id, const Leaf& leaf) {
    const std::size_t count = leaf.header.count;
    const std::string name = node_name(id);
    open_table(
        out, name, "#eef5ff", count == 0 ? 1 : count,
        name + " leaf " + std::to_string(count) + "/" + std::to_string(Tree::Leaf::kCapacity));
    for (std::size_t i = 0; i < count; ++i) {
        out << "<TD>" << key_text(leaf.keys.at(i)) << "</TD>";
    }
    if (count == 0) {
        out << "<TD> </TD>";
    }
    close_table(out);
    if (leaf.header.next_leaf.valid()) {
        out << "  " << name << " -> " << node_name(leaf.header.next_leaf)
            << " [style=dashed, color=gray50, constraint=false];\n";
    }
}

// An inner node: child ports interleaved with the separators, so each edge leaves from the
// gap between the two keys that bound its subtree.
template <typename Inner>
void write_inner(std::ostream& out, PageId id, const Inner& inner) {
    const std::size_t count = inner.header.count;
    const std::string name = node_name(id);
    open_table(out, name, "#fff4e0", 2 * count + 1,
               name + " inner L" + std::to_string(inner.header.level));
    for (std::size_t i = 0; i <= count; ++i) {
        out << "<TD PORT=\"c" << i << R"(" WIDTH="6"> </TD>)";
        if (i < count) {
            out << "<TD><B>" << key_text(inner.keys.at(i)) << "</B></TD>";
        }
    }
    close_table(out);
    for (std::size_t i = 0; i <= count; ++i) {
        out << "  " << name << ":c" << i << ":s -> " << node_name(inner.children.at(i)) << ";\n";
    }
}

}  // namespace dot_detail

// Writes the tree as a Graphviz digraph, level by level from the root. Takes the store
// separately because fixing a page is not const and tree.store() only gives const access
// (same reason as the test walk).
template <typename Tree>
void write_dot(typename Tree::store_type& store, const Tree& tree, std::ostream& out) {
    using Key = typename Tree::key_type;
    using Value = typename Tree::mapped_type;

    out << "digraph btree {\n"
        << R"(  node [shape=plaintext, fontname="Helvetica", fontsize=11];)" << "\n"
        << "  edge [arrowsize=0.6];\n"
        << "  // height " << tree.height() << ", " << tree.size() << " keys\n";

    // Level by level from the root (walk.hpp, shared with tools/viz): every inner level, then
    // the leaves left to right.
    std::vector<PageId> leaves;
    for_each_reachable_page<Key, Tree::kPageSize>(
        tree.root_id(),
        [&store](PageId id, auto&& use) {
            const auto guard = store.fix(id, Mode::Read);
            use(guard.bytes());
        },
        [&](PageId id, std::span<const std::byte, Tree::kPageSize> bytes) {
            if (detail::page_type_of<Tree::kPageSize>(bytes) == PageType::Inner) {
                dot_detail::write_inner(out, id, *as_inner<Key>(bytes));
            } else {
                dot_detail::write_leaf<Tree>(out, id, *as_leaf<Key, Value>(bytes));
                leaves.push_back(id);
            }
        });

    // All leaves on one rank: the leaf chain becomes a horizontal line.
    out << "  { rank=same;";
    for (const PageId id : leaves) {
        out << " " << dot_detail::node_name(id) << ";";
    }
    out << " }\n}\n";
}

}  // namespace bptree