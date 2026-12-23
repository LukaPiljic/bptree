#include <gtest/gtest.h>

#include <bptree/common/config.hpp>

namespace {

TEST(Config, PageSizeIsPowerOfTwo) {
    constexpr auto n = bptree::kDefaultPageSize;
    static_assert(n != 0);
    EXPECT_EQ(n & (n - 1), 0U);
}

TEST(Config, PageSizeIsMultipleOfCacheLine) { EXPECT_EQ(bptree::kDefaultPageSize % 64, 0U); }

}  // namespace