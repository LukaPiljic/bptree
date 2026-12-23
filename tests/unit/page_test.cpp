//
// Created by luka-piljic on 13/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/page/page.hpp>
#include <cstdint>
#include <memory>

namespace {

using bptree::Page;
using bptree::PageHeader;
using bptree::PageType;

TEST(Page, SizeAndAlignmentMatchPageSize) {
    static_assert(sizeof(Page<4096>) == 4096);
    static_assert(alignof(Page<4096>) == 4096);
    static_assert(sizeof(Page<128>) == 128);
    static_assert(alignof(Page<128>) == 128);
}

TEST(Page, HeapPageIsAligned) {
    auto page = std::make_unique<Page<4096>>();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): we want the address as a number
    const auto address = reinterpret_cast<std::uintptr_t>(page.get());
    EXPECT_EQ(address % alignof(Page<4096>), 0U);
}

TEST(PageHeader, DefaultsAreEmpty) {
    const PageHeader header{};
    EXPECT_EQ(header.type, PageType::Free);
    EXPECT_EQ(header.count, 0U);
    EXPECT_FALSE(header.next_leaf.valid());
    EXPECT_FALSE(header.prev_leaf.valid());
    EXPECT_FALSE(header.page_lsn.valid());
}

}  // namespace