//
// Created by luka-piljic on 15/12/2026.
//
#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>

namespace {
using bptree::Mode;
using bptree::PageId;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;

// [[no_unique_address]]: the empty comparator adds nothing, so the tree is a pointer + a PageId.
// Debug builds add the iterator modification counter, release builds do not.
static_assert(std::is_empty_v<std::less<>>);
#ifdef NDEBUG
static_assert(sizeof(Tree) == sizeof(Store*) + sizeof(PageId));
#else
static_assert(sizeof(Tree) == sizeof(Store*) + sizeof(PageId) + sizeof(std::uint64_t));
#endif
static_assert(!std::is_copy_constructible_v<Tree>);
static_assert(!std::is_copy_assignable_v<Tree>);
static_assert(std::is_nothrow_move_constructible_v<Tree>);

TEST(BTree, CreateMakesAnEmptyTreeOfHeightOne) {
    Store store{0};
    const Tree tree = Tree::create(store);
    EXPECT_EQ(tree.size(), 0U);
    EXPECT_TRUE(tree.empty());
    EXPECT_EQ(tree.height(), 1U);
    EXPECT_EQ(tree.meta_id(), bptree::meta_page_id(0));
}

TEST(BTree, CreateMakesTheRootAnEmptyLeaf) {
    Store store{2};
    const Tree tree = Tree::create(store);
    ASSERT_TRUE(tree.root_id().valid());
    EXPECT_NE(tree.root_id(), tree.meta_id());
    auto guard = store.fix(tree.root_id(), Mode::Read);
    const auto* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
    EXPECT_EQ(leaf->header.level, 0U);
    EXPECT_EQ(leaf->header.count, 0U);
    EXPECT_FALSE(leaf->header.next_leaf.valid());
    EXPECT_FALSE(leaf->header.prev_leaf.valid());
}

TEST(BTree, CreateWritesTheTreeShapeIntoTheMetaPage) {
    Store store{0};
    const Tree tree = Tree::create(store);
    auto guard = store.fix(tree.meta_id(), Mode::Read);
    const auto* meta = bptree::as_meta(guard.bytes());
    EXPECT_EQ(meta->magic, bptree::kMetaMagic);
    EXPECT_EQ(meta->page_size, 128U);
    EXPECT_EQ(meta->key_size, sizeof(U64));
    EXPECT_EQ(meta->value_size, sizeof(U64));
}

TEST(BTree, OpenSeesWhatCreateWrote) {
    Store store{1};
    const PageId root = Tree::create(store).root_id();  // the created tree object is gone
    const Tree tree = Tree::open(store);
    EXPECT_EQ(tree.root_id(), root);
    EXPECT_EQ(tree.height(), 1U);
    EXPECT_EQ(tree.size(), 0U);
}

TEST(BTree, MovedTreeKeepsWorking) {
    Store store{0};
    Tree a = Tree::create(store);
    const Tree b = std::move(a);
    EXPECT_EQ(b.height(), 1U);
    EXPECT_EQ(&b.store(), &store);
}

TEST(BTreeDeathTest, OpenOnAStoreWhosePageZeroIsNotAMetaPageAsserts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{0};
    {
        auto guard = store.allocate();
        (void)bptree::format_leaf<U64, U64>(guard.writable_bytes());
    }
    EXPECT_DEATH((void)Tree::open(store), "not a meta page");
#endif
}

TEST(BTreeDeathTest, OpenWithAnotherKeySizeAsserts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    using SmallKeyTree = bptree::BTree<U32, U64, std::less<>, 128>;
    Store store{0};
    (void)Tree::create(store);
    EXPECT_DEATH((void)SmallKeyTree::open(store), "another key size");
#endif
}

TEST(BTreeDeathTest, CreateOnAUsedStoreAsserts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{0};
    (void)Tree::create(store);
    EXPECT_DEATH((void)Tree::create(store), "meta page must be page 0");
#endif
}
}  // namespace
