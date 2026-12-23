//
// Created by luka-piljic on 15/12/2026.
//
#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/dot.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <regex>
#include <sstream>
#include <string>

namespace {

using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;

std::size_t count_node_lines(const std::string& dot) {
    // A node line looks like:  p3 [label=<...>];   (edge lines have "->")
    const std::regex node_line{R"(^  p\d+ \[label=)"};
    std::size_t nodes = 0;
    std::istringstream lines{dot};
    for (std::string line; std::getline(lines, line);) {
        if (std::regex_search(line, node_line)) {
            ++nodes;
        }
    }
    return nodes;
}

// No golden file: the text layout may change. Check the shape instead.
// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(BTreeDot, OneNodePerPage) {
    Store store{1};
    Tree tree = Tree::create(store);
    for (U64 k = 1; k <= 40; ++k) {
        EXPECT_TRUE(tree.insert(k * 10, k));
    }
    ASSERT_GE(tree.height(), 3U);

    std::ostringstream out;
    bptree::write_dot(store, tree, out);
    const std::string dot = out.str();
    EXPECT_NE(dot.find("digraph"), std::string::npos);
    EXPECT_NE(dot.find("rank=same"), std::string::npos);
    EXPECT_NE(dot.find("style=dashed"), std::string::npos);
    EXPECT_EQ(count_node_lines(dot), store.page_count() - 1);  // every page but the meta page
}

TEST(BTreeDot, EscapesCharArrayKeys) {
    using Key = std::array<char, 16>;
    using CharTree = bptree::BTree<Key, U64, std::less<>, 256>;
    bptree::InMemoryPageStore<256> store{1};
    CharTree tree = CharTree::create(store);
    EXPECT_TRUE(tree.insert(Key{'a', '<', 'b', '>', '&'}, 1));

    std::ostringstream out;
    bptree::write_dot(store, tree, out);
    EXPECT_NE(out.str().find("a&lt;b&gt;&amp;"), std::string::npos);
}

}  // namespace