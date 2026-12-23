//
// Created by luka-piljic on 13/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using bptree::Mode;
using bptree::PageId;
using Store = bptree::InMemoryPageStore<4096>;

struct NotAStore {};
static_assert(!bptree::PageStoreFor<NotAStore, 4096>);

TEST(InMemoryPageStore, AllocateReturnsDistinctIdsInTheStoresSegment) {
    Store store{3};
    std::unordered_set<PageId> ids;
    for (int i = 0; i < 100; ++i) {
        auto guard = store.allocate();
        EXPECT_EQ(guard.id().segment(), 3U);
        EXPECT_TRUE(ids.insert(guard.id()).second);
    }
    EXPECT_EQ(ids.size(), 100U);
}

TEST(InMemoryPageStore, NewPageIsZeroFilledAndPinnedOnce) {
    Store store{0};
    auto guard = store.allocate();
    EXPECT_EQ(guard.mode(), Mode::Write);
    EXPECT_EQ(store.pin_count(guard.id()), 1U);
    for (const std::byte b : guard.bytes()) {
        ASSERT_EQ(std::to_integer<int>(b), 0);
    }
}

TEST(InMemoryPageStore, WrittenBytesAreVisibleThroughALaterReadGuard) {
    Store store{0};
    PageId id;
    {
        auto writer = store.allocate();
        id = writer.id();
        writer.writable_bytes()[100] = std::byte{0xAB};
    }
    auto reader = store.fix(id, Mode::Read);
    EXPECT_EQ(std::to_integer<int>(reader.bytes()[100]), 0xAB);
}

TEST(InMemoryPageStore, PinCountFollowsGuardLifetimes) {
    Store store{0};
    PageId id = store.allocate().id();  // guard dies at the end of this statement
    EXPECT_EQ(store.pin_count(id), 0U);
    {
        auto first = store.fix(id, Mode::Read);
        auto second = store.fix(id, Mode::Read);
        EXPECT_EQ(store.pin_count(id), 2U);
    }
    EXPECT_EQ(store.pin_count(id), 0U);
}

TEST(InMemoryPageStore, WriteGuardMarksThePageDirty) {
    Store store{0};
    PageId id = store.allocate().id();  // allocate() hands out a Write guard
    EXPECT_TRUE(store.is_dirty(id));
}

TEST(InMemoryPageStore, FreedIdIsReused) {
    Store store{0};
    const PageId first = store.allocate().id();
    const PageId second = store.allocate().id();
    store.free(first);
    EXPECT_EQ(store.allocate().id(), first);
    EXPECT_EQ(store.page_count(), 2U);  // no new slot was needed
    EXPECT_NE(first, second);
}

TEST(InMemoryPageStore, ReusedPageIsZeroFilledAgain) {
    Store store{0};
    PageId id;
    {
        auto guard = store.allocate();
        id = guard.id();
        guard.writable_bytes()[0] = std::byte{9};
    }
    store.free(id);
    auto again = store.allocate();
    EXPECT_EQ(std::to_integer<int>(again.bytes()[0]), 0);
}

// The trap: with a plain std::vector of pages, growing would move the pages under the guard.
TEST(InMemoryPageStore, GuardSurvivesTheStoreGrowing) {
    Store store{0};
    auto guard = store.allocate();
    guard.writable_bytes()[0] = std::byte{42};
    for (int i = 0; i < 1000; ++i) {
        auto temporary = store.allocate();
    }
    EXPECT_EQ(std::to_integer<int>(guard.bytes()[0]), 42);
}

TEST(InMemoryPageStore, WorksWithSmallPages) {
    bptree::InMemoryPageStore<128> store{0};
    auto guard = store.allocate();
    EXPECT_EQ(guard.bytes().size(), 128U);
}

// pinned_count() counts pages, not pins: a page fixed twice counts once, and it drops back
// only when the last guard on it is gone. pinned_pages() names them.
TEST(InMemoryPageStore, PinnedCountCountsPagesNotPins) {
    Store store{0};
    const PageId a = store.allocate().id();
    const PageId b = store.allocate().id();
    EXPECT_EQ(store.pinned_count(), 0U);
    EXPECT_TRUE(store.pinned_pages().empty());
    {
        auto first = store.fix(a, Mode::Read);
        auto second = store.fix(a, Mode::Read);
        EXPECT_EQ(store.pinned_count(), 1U);
        EXPECT_EQ(store.pin_count(a), 2U);
        {
            auto other = store.fix(b, Mode::Write);
            EXPECT_EQ(store.pinned_count(), 2U);
            EXPECT_EQ(store.pinned_pages(), (std::vector<PageId>{a, b}));
        }
        EXPECT_EQ(store.pinned_count(), 1U);
        first = std::move(second);  // move-assign unfixes the old one: a is still fixed once
        EXPECT_EQ(store.pinned_count(), 1U);
        EXPECT_EQ(store.pin_count(a), 1U);
    }
    EXPECT_EQ(store.pinned_count(), 0U);

    // allocate() hands out a fixed page, and freeing needs it unfixed first.
    {
        auto fresh = store.allocate();
        EXPECT_EQ(store.pinned_count(), 1U);
    }
    EXPECT_EQ(store.pinned_count(), 0U);
}

TEST(InMemoryPageStoreDeathTest, MisuseIsCaught) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{0};
    const PageId id = store.allocate().id();
    store.free(id);
    EXPECT_DEATH(store.free(id), "not allocated");                   // double free
    EXPECT_DEATH((void)store.fix(id, Mode::Read), "not allocated");  // fix after free

    const PageId live = store.allocate().id();
    {
        auto pinned = store.fix(live, Mode::Read);
        EXPECT_DEATH(store.free(live), "still pinned");  // free while pinned
    }
    EXPECT_DEATH((void)store.fix(PageId::make(7, 0), Mode::Read), "another segment");
    EXPECT_DEATH((void)store.fix(PageId::make(0, 999), Mode::Read), "out of range");
#endif
}

}  // namespace
