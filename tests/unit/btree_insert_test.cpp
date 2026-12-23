//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <vector>

namespace {

using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
static_assert(Tree::Leaf::kCapacity == 6);

// The value of key k is k * 100 in every test.
std::optional<U64> expected_value(const std::vector<U64>& inserted, U64 key) {
    if (std::ranges::find(inserted, key) == inserted.end()) {
        return std::nullopt;
    }
    return key * 100;
}

// Checks EVERY key and every gap, not just the new key: an off-by-one in the shift stays
// inside the page (ASan is silent), so only exact checks of all slots catch it.
void expect_exactly(const Tree& tree, const std::vector<U64>& inserted) {
    EXPECT_EQ(tree.size(), inserted.size());
    for (U64 probe = 0; probe <= 70; ++probe) {
        EXPECT_EQ(tree.get(probe), expected_value(inserted, probe)) << "probe " << probe;
    }
}

void insert_and_check_all(const std::vector<U64>& order) {
    Store store{1};
    Tree tree = Tree::create(store);
    std::vector<U64> inserted;
    for (const U64 k : order) {
        EXPECT_TRUE(tree.insert(k, k * 100)) << "key " << k;
        inserted.push_back(k);
        expect_exactly(tree, inserted);
    }
}

TEST(BTreeInsert, FillLeafAscending) { insert_and_check_all({10, 20, 30, 40, 50, 60}); }

TEST(BTreeInsert, FillLeafDescending) { insert_and_check_all({60, 50, 40, 30, 20, 10}); }

TEST(BTreeInsert, FillLeafShuffled) {
    std::vector<U64> keys{10, 20, 30, 40, 50, 60};
    std::mt19937 rng{42};  // NOLINT(cert-msc32-c,cert-msc51-cpp): fixed seed, reproducible
    for (int round = 0; round < 20; ++round) {
        std::ranges::shuffle(keys, rng);
        insert_and_check_all(keys);
    }
}

TEST(BTreeInsert, DuplicateIsRejectedAndKeepsOldValue) {
    Store store{1};
    Tree tree = Tree::create(store);
    EXPECT_TRUE(tree.insert(7, 700));
    EXPECT_FALSE(tree.insert(7, 999));
    EXPECT_EQ(tree.get(7), std::optional<U64>{700});
    EXPECT_EQ(tree.size(), 1U);
}

TEST(BTreeInsert, InsertOrAssignNewAndExisting) {
    Store store{1};
    Tree tree = Tree::create(store);
    EXPECT_TRUE(tree.insert_or_assign(5, 500));  // new key
    EXPECT_EQ(tree.size(), 1U);
    EXPECT_FALSE(tree.insert_or_assign(5, 555));  // existing key: value overwritten
    EXPECT_EQ(tree.get(5), std::optional<U64>{555});
    EXPECT_EQ(tree.size(), 1U);
}

TEST(BTreeInsert, LeavesNothingPinned) {
    Store store{1};
    Tree tree = Tree::create(store);
    EXPECT_TRUE(tree.insert(1, 100));
    for (std::uint64_t n = 0; n < store.page_count(); ++n) {
        EXPECT_EQ(store.pin_count(bptree::PageId::make(1, n)), 0U) << "page " << n;
    }
}

}  // namespace