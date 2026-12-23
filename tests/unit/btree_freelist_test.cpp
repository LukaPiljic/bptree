//
// Created by luka-piljic on 16/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <utility>

#include "support/pins.hpp"

namespace bptree::test {
// The tree's free list helpers are private; tests reach them through this friend.
struct BTreeAccess {
    template <typename Tree>
    static auto allocate_node(Tree& tree) {
        return tree.allocate_node();
    }
    template <typename Tree, typename Guard>
    static void free_node(Tree& tree, Guard&& guard) {
        tree.free_node(std::forward<Guard>(guard));
    }
};
}  // namespace bptree::test

namespace {
using bptree::test::expect_no_pins;

using bptree::Mode;
using bptree::PageId;
using bptree::PageType;
using bptree::test::BTreeAccess;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;

PageId free_list_head(Store& store) {
    const auto guard = store.fix(bptree::meta_page_id(store.segment()), Mode::Read);
    return bptree::as_meta(guard.bytes())->free_list_head;
}

PageType type_of(Store& store, PageId id) {
    const auto guard = store.fix(id, Mode::Read);
    return bptree::detail::page_type_of<128>(guard.bytes());
}

// A page from allocate_node() that is not linked into the tree, freed right away.
PageId allocate_and_free(Tree& tree) {
    auto guard = BTreeAccess::allocate_node(tree);
    const PageId id = guard.id();
    BTreeAccess::free_node(tree, std::move(guard));
    return id;
}

TEST(BTreeFreeList, NewTreeHasAnEmptyFreeList) {
    Store store{1};
    const Tree tree = Tree::create(store);
    EXPECT_FALSE(free_list_head(store).valid());
    tree.validate();
    expect_no_pins(tree.store());
}

TEST(BTreeFreeList, FreedPageBecomesTheHeadAndIsTypedFree) {
    Store store{1};
    Tree tree = Tree::create(store);
    const PageId id = allocate_and_free(tree);
    EXPECT_EQ(free_list_head(store), id);
    EXPECT_EQ(type_of(store, id), PageType::Free);
    tree.validate();  // page accounting: meta + root leaf + 1 free page
    expect_no_pins(tree.store());
}

TEST(BTreeFreeList, AllocateReusesTheFreedPageZeroFilled) {
    Store store{1};
    Tree tree = Tree::create(store);
    const PageId id = allocate_and_free(tree);
    const std::size_t pages = store.page_count();

    auto guard = BTreeAccess::allocate_node(tree);
    EXPECT_EQ(guard.id(), id);
    EXPECT_EQ(store.page_count(), pages);  // the store did not grow
    EXPECT_FALSE(free_list_head(store).valid());
    for (const std::byte b : guard.bytes()) {
        ASSERT_EQ(b, std::byte{0});  // same promise as store.allocate()
    }
    BTreeAccess::free_node(tree, std::move(guard));
}

TEST(BTreeFreeList, ReuseIsLastInFirstOut) {
    Store store{1};
    Tree tree = Tree::create(store);
    auto a = BTreeAccess::allocate_node(tree);
    auto b = BTreeAccess::allocate_node(tree);
    auto c = BTreeAccess::allocate_node(tree);
    const PageId ids[] = {a.id(), b.id(), c.id()};  // NOLINT(*-avoid-c-arrays): three ids
    BTreeAccess::free_node(tree, std::move(a));
    BTreeAccess::free_node(tree, std::move(b));
    BTreeAccess::free_node(tree, std::move(c));
    tree.validate();
    expect_no_pins(tree.store());

    auto again = BTreeAccess::allocate_node(tree);
    EXPECT_EQ(again.id(), ids[2]);
    BTreeAccess::free_node(tree, std::move(again));
    tree.validate();
    expect_no_pins(tree.store());
}

TEST(BTreeFreeList, EmptyListGrowsTheStore) {
    Store store{1};
    Tree tree = Tree::create(store);
    const std::size_t pages = store.page_count();
    {
        auto guard = BTreeAccess::allocate_node(tree);
        EXPECT_EQ(guard.id().page_number(), pages);
        BTreeAccess::free_node(tree, std::move(guard));
    }
    EXPECT_EQ(store.page_count(), pages + 1);
}

// Splits go through allocate_node(): after 100 inserts, a freed page is reused by the next
// split, and the accounting holds the whole time.
TEST(BTreeFreeList, SplitsReuseFreedPages) {
    Store store{1};
    Tree tree = Tree::create(store);
    for (U64 k = 0; k < 100; ++k) {
        ASSERT_TRUE(tree.insert(k, k));
    }
    tree.validate();
    expect_no_pins(tree.store());
    const PageId freed = allocate_and_free(tree);
    const std::size_t pages = store.page_count();
    U64 k = 100;
    while (free_list_head(store).valid()) {
        ASSERT_TRUE(tree.insert(k, k));
        ++k;
    }
    tree.validate();
    expect_no_pins(tree.store());
    EXPECT_EQ(store.page_count(), pages);
    EXPECT_EQ(type_of(store, freed), PageType::Leaf);  // ascending inserts split leaves
}

TEST(BTreeFreeListDeathTest, ViewingAFreedPageAsALeafAsserts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    Tree tree = Tree::create(store);
    const PageId id = allocate_and_free(tree);
    const auto guard = store.fix(id, Mode::Read);
    EXPECT_DEATH((void)(bptree::as_leaf<U64, U64>(guard.bytes())), "not a leaf");
#endif
}

TEST(BTreeFreeListDeathTest, ValidateFindsACycle) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    Tree tree = Tree::create(store);
    const PageId first = allocate_and_free(tree);
    (void)allocate_and_free(tree);  // head -> second -> first
    {
        auto guard = store.fix(first, Mode::Write);
        bptree::as_free(guard.writable_bytes())->next_free = free_list_head(store);
    }
    EXPECT_DEATH(tree.validate(), "free list has a cycle");
#endif
}

TEST(BTreeFreeListDeathTest, ValidateFindsALeakedPage) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const Tree tree = Tree::create(store);
    { auto stray = store.allocate(); }  // allocated, but neither in the tree nor on the list
    EXPECT_DEATH(tree.validate(), "page leak");
#endif
}

}  // namespace