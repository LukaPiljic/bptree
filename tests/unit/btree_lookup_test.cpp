//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <vector>

#include "hand_built_tree.hpp"

namespace {
using bptree::Mode;
using bptree::PageId;
using hand_built::kPresent;
using hand_built::Store;
using hand_built::Tree;
using hand_built::U64;

void build_hand_tree(Store& store) { (void)hand_built::build(store); }

std::optional<U64> expected_value(U64 key) {
    if (std::ranges::find(kPresent, key) == kPresent.end()) {
        return std::nullopt;
    }
    return key * 100;
}

TEST(BTreeLookup, EmptyTreeFindsNothing) {
    Store store{1};
    const Tree tree = Tree::create(store);
    for (const U64 k : {U64{0}, U64{1}, U64{42}, ~U64{0}}) {
        EXPECT_EQ(tree.get(k), std::nullopt) << "key " << k;
        EXPECT_FALSE(tree.contains(k)) << "key " << k;
    }
}

TEST(BTreeLookup, OpenSeesHandBuiltShape) {
    Store store{1};
    build_hand_tree(store);
    const Tree tree = Tree::open(store);
    EXPECT_EQ(tree.height(), 2U);
    EXPECT_EQ(tree.size(), kPresent.size());
}

// Every key, every gap between keys, below the smallest and above the largest.
TEST(BTreeLookup, FindsEveryKeyAndNothingElse) {
    Store store{1};
    build_hand_tree(store);
    const Tree tree = Tree::open(store);
    for (U64 k = 0; k <= 90; ++k) {
        EXPECT_EQ(tree.get(k), expected_value(k)) << "key " << k;
        EXPECT_EQ(tree.contains(k), expected_value(k).has_value()) << "key " << k;
    }
    EXPECT_FALSE(tree.contains(~U64{0}));
}

// A key equal to a separator lives in the RIGHT child (upper_bound in inner nodes).
TEST(BTreeLookup, KeyEqualToSeparatorIsFoundInRightChild) {
    Store store{1};
    build_hand_tree(store);
    const Tree tree = Tree::open(store);
    EXPECT_EQ(tree.get(40), std::optional<U64>{4000});
    EXPECT_EQ(tree.get(60), std::optional<U64>{6000});
}

TEST(BTreeLookup, LeavesNothingPinned) {
    Store store{1};
    build_hand_tree(store);
    const Tree tree = Tree::open(store);
    (void)tree.get(50);
    for (std::uint64_t n = 0; n < store.page_count(); ++n) {
        EXPECT_EQ(store.pin_count(PageId::make(1, n)), 0U) << "page " << n;
    }
}

// Root says level 2 and the meta page says height 3, but the root's children are leaves
// (level 0): two levels below their parent. A wrong level is the first sign of a bad split.
TEST(BTreeLookupDeathTest, ChildLevelMustBeOneBelowParent) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    build_hand_tree(store);
    {
        auto meta_guard = store.fix(bptree::meta_page_id(1), Mode::Write);
        bptree::MetaNode* meta = bptree::as_meta(meta_guard.writable_bytes());
        auto root_guard = store.fix(meta->root, Mode::Write);
        bptree::as_inner<U64>(root_guard.writable_bytes())->header.level = 2;
        meta->height = 3;
    }
    const Tree tree = Tree::open(store);
    EXPECT_DEATH((void)tree.get(10), "one below its parent");
#endif
}
}  // namespace
