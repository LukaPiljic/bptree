//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <bptree/btree/meta.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace {
using bptree::MetaNode;
using bptree::PageId;
using bptree::PageType;
using U64 = std::uint64_t;

void fill_meta(MetaNode& meta) {
    meta.key_size = sizeof(U64);
    meta.value_size = sizeof(std::uint32_t);
    meta.root = PageId::make(7, 42);
    meta.free_list_head = PageId::make(7, 9);
    meta.size = 123'456'789'012ULL;
    meta.height = 3;
}

// Split into small helpers: each EXPECT_* adds to clang-tidy's cognitive complexity count.
void expect_identity(const MetaNode& meta, std::size_t page_size) {
    EXPECT_EQ(meta.header.type, PageType::Meta);
    EXPECT_EQ(meta.header.level, 0U);
    EXPECT_EQ(meta.magic, bptree::kMetaMagic);
    EXPECT_EQ(meta.format_version, bptree::kMetaFormatVersion);
    EXPECT_EQ(meta.page_size, page_size);
}

void expect_fresh_meta(const MetaNode& meta, std::size_t page_size) {
    expect_identity(meta, page_size);
    EXPECT_FALSE(meta.root.valid());
    EXPECT_FALSE(meta.free_list_head.valid());
    EXPECT_EQ(meta.size, 0U);
    EXPECT_EQ(meta.height, 0U);
}

void expect_filled_shape(const MetaNode& meta) {
    EXPECT_EQ(meta.key_size, sizeof(U64));
    EXPECT_EQ(meta.value_size, sizeof(std::uint32_t));
    EXPECT_EQ(meta.reserved, 0U);
}

void expect_filled_tree_state(const MetaNode& meta) {
    EXPECT_EQ(meta.root, PageId::make(7, 42));
    EXPECT_EQ(meta.free_list_head, PageId::make(7, 9));
    EXPECT_EQ(meta.size, 123'456'789'012ULL);
    EXPECT_EQ(meta.height, 3U);
}

void expect_filled_meta(const MetaNode& meta, std::size_t page_size) {
    expect_identity(meta, page_size);
    expect_filled_shape(meta);
    expect_filled_tree_state(meta);
}

template <std::size_t P>
void check_meta_round_trip() {
    auto page = std::make_unique<bptree::Page<P>>();
    const std::span<std::byte, P> bytes{page->bytes};
    {
        MetaNode* meta = bptree::format_meta(bytes);
        expect_fresh_meta(*meta, P);
        fill_meta(*meta);
    }  // drop the pointer, keep only the bytes
    expect_filled_meta(*bptree::as_meta(std::span<const std::byte, P>{bytes}), P);
}

TEST(Meta, RoundTrip128) { check_meta_round_trip<128>(); }
TEST(Meta, RoundTrip4k) { check_meta_round_trip<4096>(); }

TEST(Meta, MagicReadsAsBptrInThePageBytes) {
    auto page = std::make_unique<bptree::Page<128>>();
    (void)bptree::format_meta(std::span<std::byte, 128>{page->bytes});
    const auto at = offsetof(MetaNode, magic);
    EXPECT_EQ(page->bytes.at(at + 0), std::byte{'B'});
    EXPECT_EQ(page->bytes.at(at + 1), std::byte{'P'});
    EXPECT_EQ(page->bytes.at(at + 2), std::byte{'T'});
    EXPECT_EQ(page->bytes.at(at + 3), std::byte{'R'});
}

TEST(Meta, MetaPageIdIsPageZeroOfTheSegment) {
    EXPECT_EQ(bptree::meta_page_id(5), PageId::make(5, 0));
    EXPECT_EQ(bptree::meta_page_id(5).page_number(), bptree::kMetaPageNumber);
}

// The store, not the tree, decides where numbering starts. A fresh store hands out 0 first,
// so the tree's first allocate() is the meta page.
TEST(Meta, FirstAllocateOfAFreshStoreIsPageZero) {
    bptree::InMemoryPageStore<128> store{4};
    auto guard = store.allocate();
    EXPECT_EQ(guard.id(), bptree::meta_page_id(4));
}

TEST(MetaDeathTest, ViewingALeafAsMetaAsserts) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    auto page = std::make_unique<bptree::Page<4096>>();
    const std::span<std::byte, 4096> bytes{page->bytes};
    (void)bptree::format_leaf<U64, U64>(bytes);
    EXPECT_DEATH((void)bptree::as_meta(bytes), "not a meta page");
#endif
}
}  // namespace
