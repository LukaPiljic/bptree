//
// Created by luka-piljic on 13/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/page/page_guard.hpp>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace {

using bptree::Mode;
using bptree::PageId;

// A tiny fake store that only counts fix/unfix calls.
struct FakeStore {
    static constexpr std::size_t kPageSize = 128;
    using PageType = bptree::Page<kPageSize>;
    using Guard = bptree::PageGuard<FakeStore>;

    Guard fix(PageId id, Mode mode) {
        ++fixes;
        return Guard{*this, id, page, mode};
    }
    void unfix(PageId id, Mode /*mode*/) noexcept {
        ++unfixes;
        last_unfixed = id;
    }

    PageType page;
    int fixes = 0;
    int unfixes = 0;
    PageId last_unfixed;
};

using Guard = FakeStore::Guard;

static_assert(!std::is_copy_constructible_v<Guard>);
static_assert(!std::is_copy_assignable_v<Guard>);
static_assert(std::is_nothrow_move_constructible_v<Guard>);
static_assert(std::is_nothrow_move_assignable_v<Guard>);
static_assert(std::is_nothrow_destructible_v<Guard>);

TEST(PageGuard, DestructorUnfixesExactlyOnce) {
    FakeStore store;
    {
        Guard guard = store.fix(PageId::make(0, 1), Mode::Read);
        EXPECT_TRUE(guard.valid());
        EXPECT_EQ(store.unfixes, 0);
    }
    EXPECT_EQ(store.fixes, 1);
    EXPECT_EQ(store.unfixes, 1);
}

TEST(PageGuard, MovedGuardUnfixesOnceInTotal) {
    FakeStore store;
    {
        Guard first = store.fix(PageId::make(0, 1), Mode::Read);
        {
            Guard second = std::move(first);
            // A moved-from guard is defined to be empty; that is exactly what this checks.
            EXPECT_FALSE(
                first.valid());  // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
            EXPECT_TRUE(second.valid());
        }
        EXPECT_EQ(store.unfixes, 1);  // second died, owns the duty
    }
    EXPECT_EQ(store.unfixes, 1);  // first died, owns nothing
}

TEST(PageGuard, MoveAssignmentUnfixesTheOldPage) {
    FakeStore store;
    const PageId old_id = PageId::make(0, 1);
    const PageId new_id = PageId::make(0, 2);
    {
        Guard guard = store.fix(old_id, Mode::Read);
        guard = store.fix(new_id, Mode::Read);
        EXPECT_EQ(store.unfixes, 1);
        EXPECT_EQ(store.last_unfixed, old_id);
        EXPECT_EQ(guard.id(), new_id);
    }
    EXPECT_EQ(store.unfixes, 2);
    EXPECT_EQ(store.last_unfixed, new_id);
}

TEST(PageGuard, SelfMoveAssignmentIsHarmless) {
    FakeStore store;
    {
        Guard guard = store.fix(PageId::make(0, 1), Mode::Read);
        Guard& alias = guard;  // through a reference, to avoid the -Wself-move warning
        guard = std::move(alias);
        EXPECT_TRUE(guard.valid());
        EXPECT_EQ(store.unfixes, 0);
    }
    EXPECT_EQ(store.unfixes, 1);
}

TEST(PageGuard, WriteModeGivesWritableBytes) {
    FakeStore store;
    Guard guard = store.fix(PageId::make(0, 1), Mode::Write);
    guard.writable_bytes()[0] = std::byte{7};
    EXPECT_EQ(std::to_integer<int>(store.page.bytes[0]), 7);
    EXPECT_EQ(std::to_integer<int>(guard.bytes()[0]), 7);
}

TEST(PageGuardDeathTest, ReadGuardCannotWrite) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    FakeStore store;
    Guard guard = store.fix(PageId::make(0, 1), Mode::Read);
    EXPECT_DEATH((void)guard.writable_bytes(), "Write mode");
#endif
}

}  // namespace