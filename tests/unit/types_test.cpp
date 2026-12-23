#include <gtest/gtest.h>

#include <array>
#include <bptree/common/types.hpp>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace {

using bptree::kMaxPageNumber;
using bptree::kMaxSegment;
using bptree::PageId;

static_assert(sizeof(PageId) == 8);
static_assert(std::is_trivially_copyable_v<PageId>);
static_assert(PageId::make(3, 42).segment() == 3);
static_assert(PageId::make(3, 42).page_number() == 42);
static_assert(!PageId{}.valid());
static_assert(PageId::make(0, 0).valid());

TEST(PageId, RoundTrip) {
    const std::array<std::pair<std::uint16_t, std::uint64_t>, 5> cases{
        {{0, 0}, {1, 1}, {7, 123'456}, {0xABCD, 0x1234'5678'9ABC}, {kMaxSegment, kMaxPageNumber}}};
    for (const auto& [seg, page] : cases) {
        const PageId id = PageId::make(seg, page);
        EXPECT_EQ(id.segment(), seg);
        EXPECT_EQ(id.page_number(), page);
        EXPECT_TRUE(id.valid());
    }
}

TEST(PageId, MaxIdIsNotInvalid) {
    EXPECT_NE(PageId::make(kMaxSegment, kMaxPageNumber), PageId::invalid());
}

TEST(PageId, OrdersBySegmentThenPage) {
    EXPECT_LT(PageId::make(0, kMaxPageNumber), PageId::make(1, 0));
    EXPECT_LT(PageId::make(2, 5), PageId::make(2, 6));
}

TEST(PageId, Hashable) {
    std::unordered_set<PageId> set{PageId::make(0, 1), PageId::make(0, 1), PageId::make(1, 1)};
    EXPECT_EQ(set.size(), 2U);
}

TEST(PageIdDeathTest, PageNumberWith49BitsAsserts) {
    EXPECT_DEBUG_DEATH((void)PageId::make(0, std::uint64_t{1} << 48), "48 bits");
}

}  // namespace