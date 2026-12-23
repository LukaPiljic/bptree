//
// Created by luka-piljic on 13/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/common/assert.hpp>

namespace {

TEST(Assert, PassingAssertDoesNothing) { BPTREE_ASSERT(1 + 1 == 2, "math is broken"); }

// The complexity score comes from gtest's EXPECT_DEATH macro expansion, not from this code.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST(AssertDeathTest, FailingAssertPrintsMessageAndAborts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    EXPECT_DEATH(BPTREE_ASSERT(false, "boom"), "boom");
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion, see above
TEST(AssertDeathTest, MessageContainsConditionAndFile) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    EXPECT_DEATH(BPTREE_ASSERT(1 > 2, "x"), "assert_test.cpp.*1 > 2");
#endif
}

TEST(Assert, ConditionIsNotEvaluatedInRelease) {
#ifdef NDEBUG
    int calls = 0;
    auto side_effect = [&calls] {
        ++calls;
        return true;
    };
    BPTREE_ASSERT(side_effect(), "unused");
    EXPECT_EQ(calls, 0);
#else
    GTEST_SKIP() << "this test only applies to release builds";
#endif
}

}  // namespace