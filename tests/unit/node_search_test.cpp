//
// Created by luka-piljic on 15/12/2026.
//

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/node_search.hpp>
#include <bptree/btree/node_view.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {

using U64 = std::uint64_t;

// Formats a leaf whose keys are 10, 20, 30, ... (count keys).
template <std::size_t P>
struct LeafFixture {
    using Node = bptree::LeafNode<U64, U64, P>;
    explicit LeafFixture(std::size_t count, bool descending = false)
        : page{std::make_unique<bptree::Page<P>>()},
          leaf{bptree::format_leaf<U64, U64>(std::span<std::byte, P>{page->bytes})} {
        for (std::size_t i = 0; i < count; ++i) {
            leaf->keys.at(i) = descending ? (count - i) * 10 : (i + 1) * 10;
        }
        leaf->header.count = static_cast<std::uint16_t>(count);
    }
    std::unique_ptr<bptree::Page<P>> page;
    Node* leaf;  // declared after page: initialised from it
};

TEST(LowerBoundSlot, EmptyLeaf) {
    LeafFixture<4096> f{0};
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{5}), 0U);
}

TEST(LowerBoundSlot, OneKey) {
    LeafFixture<4096> f{1};                                     // key 10
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{5}), 0U);   // below
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{10}), 0U);  // equal
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{15}), 1U);  // above
}

TEST(LowerBoundSlot, EveryProbeAgainstAFullLeaf) {
    using Fixture = LeafFixture<128>;
    Fixture f{Fixture::Node::kCapacity};  // keys 10, 20, ... 60
    const std::size_t n = Fixture::Node::kCapacity;
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{1}), 0U);          // smaller than all
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{10 * n + 1}), n);  // larger than all
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{(i + 1) * 10}), i);  // equal to each key
        EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{(i + 1) * 10 + 5}), i + 1);  // between two
    }
}

TEST(LowerBoundSlot, IgnoresUnusedSlots) {
    LeafFixture<4096> f{3};  // keys 10, 20, 30
    f.leaf->keys.at(3) = 5;  // garbage after count must not be searched
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{100}), 3U);
}

TEST(LowerBoundSlot, DescendingComparator) {
    LeafFixture<4096> f{4, /*descending=*/true};  // keys 40, 30, 20, 10
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{40}, std::greater<>{}), 0U);
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{25}, std::greater<>{}), 2U);
    EXPECT_EQ(bptree::lower_bound_slot(*f.leaf, U64{5}, std::greater<>{}), 4U);
}

TEST(ChildSlot, EveryChildIndexFromZeroToCount) {
    using Node = bptree::InnerNode<U64, 128>;
    auto page = std::make_unique<bptree::Page<128>>();
    Node* inner = bptree::format_inner<U64>(std::span<std::byte, 128>{page->bytes}, 1);
    const std::size_t n = Node::kCapacity;  // separators 10, 20, ...
    for (std::size_t i = 0; i < n; ++i) {
        inner->keys.at(i) = (i + 1) * 10;
    }
    inner->header.count = static_cast<std::uint16_t>(n);

    EXPECT_EQ(bptree::child_slot(*inner, U64{5}), 0U);  // below sep[0]
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT_EQ(bptree::child_slot(*inner, U64{(i + 1) * 10}), i + 1);  // equal to sep[i]: right
        EXPECT_EQ(bptree::child_slot(*inner, U64{(i + 1) * 10 + 5}),
                  i + 1);  // between sep[i], [i+1]
    }
    EXPECT_EQ(bptree::child_slot(*inner, U64{10 * n + 1}), n);  // above all: last child
}

// Randomized: fixed seed, compared against std::lower_bound on a plain vector.
template <std::size_t P>
void random_leaf_test(std::uint64_t seed) {
    using Node = bptree::LeafNode<U64, U64, P>;
    SCOPED_TRACE("seed = " + std::to_string(seed));
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 200; ++round) {
        auto page = std::make_unique<bptree::Page<P>>();
        Node* leaf = bptree::format_leaf<U64, U64>(std::span<std::byte, P>{page->bytes});
        std::vector<U64> keys;
        const std::size_t count = rng() % (Node::kCapacity + 1);
        for (std::size_t i = 0; i < count; ++i) {
            keys.push_back(rng() % 1000);
        }
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        for (std::size_t i = 0; i < keys.size(); ++i) {
            leaf->keys.at(i) = keys.at(i);
        }
        leaf->header.count = static_cast<std::uint16_t>(keys.size());
        for (int probe = 0; probe < 50; ++probe) {
            const U64 key = rng() % 1100;
            const auto expected = static_cast<std::size_t>(
                std::lower_bound(keys.begin(), keys.end(), key) - keys.begin());
            ASSERT_EQ(bptree::lower_bound_slot(*leaf, key), expected) << "key " << key;
        }
    }
}

TEST(LowerBoundSlot, RandomizedAgainstStdLowerBound4k) { random_leaf_test<4096>(12345); }
TEST(LowerBoundSlot, RandomizedAgainstStdLowerBound128) { random_leaf_test<128>(12345); }

}  // namespace