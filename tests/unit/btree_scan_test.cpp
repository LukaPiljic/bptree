//
// Created by luka-piljic on 16/12/2026.
//

// scan(lo, hi, f): the batch interface. f gets one (keys, values) pair of spans per leaf. The
// result must be exactly what range(lo, hi) yields, for the same boundary cases, and the scan
// must stop when f says so and leave no page pinned.

#include <gtest/gtest.h>

#include <bptree/btree/btree.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vector>

#include "support/pins.hpp"

namespace {

using bptree::ScanStep;
using bptree::test::expect_no_pins;
using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<128>;  // leaf capacity 6
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;
using Entries = std::vector<std::pair<U64, U64>>;

// What scan() hands out, flattened, plus how many calls (leaves) it took.
struct Scanned {
    Entries entries;
    std::size_t calls = 0;
};

Scanned scan_all(const Tree& tree, U64 lo, U64 hi) {
    Scanned out;
    tree.scan(lo, hi, [&out](std::span<const U64> keys, std::span<const U64> values) {
        EXPECT_EQ(keys.size(), values.size());
        EXPECT_FALSE(keys.empty()) << "scan() must skip leaves with nothing in range";
        for (std::size_t i = 0; i < keys.size(); ++i) {
            out.entries.emplace_back(keys[i], values[i]);
        }
        ++out.calls;
    });
    return out;
}

Entries via_range(const Tree& tree, U64 lo, U64 hi) {
    Entries out;
    for (const auto& entry : tree.range(lo, hi)) {
        out.push_back(entry);
    }
    return out;
}

class BTreeScan : public ::testing::Test {
   protected:
    void SetUp() override {
        for (U64 k = 10; k <= 600; k += 10) {
            ASSERT_TRUE(tree_.insert(k, k * 3));
        }
    }

    void expect_same_as_range(U64 lo, U64 hi) {
        EXPECT_EQ(scan_all(tree_, lo, hi).entries, via_range(tree_, lo, hi))
            << "scan(" << lo << ", " << hi << ")";
        expect_no_pins(store_);
    }

    [[nodiscard]] const Tree& tree() const { return tree_; }
    [[nodiscard]] const Store& store() const { return store_; }

   private:
    Store store_{1};
    Tree tree_ = Tree::create(store_);
};

TEST_F(BTreeScan, SameAsRangeForTheBoundaryCases) {
    expect_same_as_range(100, 100);  // empty, on a key
    expect_same_as_range(101, 109);  // empty, between keys
    expect_same_as_range(0, 10);     // below all keys
    expect_same_as_range(700, 800);  // above all keys
    expect_same_as_range(0, 1000);   // everything
    expect_same_as_range(10, 600);   // hi excluded
    expect_same_as_range(55, 365);   // between keys at both ends, many leaves
    expect_same_as_range(595, 1000);
}

TEST_F(BTreeScan, SameAsRangeForEveryPairOfBounds) {
    for (U64 lo = 0; lo <= 620; lo += 5) {
        for (U64 hi = lo; hi <= 620; hi += 35) {
            EXPECT_EQ(scan_all(tree(), lo, hi).entries, via_range(tree(), lo, hi))
                << "scan(" << lo << ", " << hi << ")";
        }
    }
    expect_no_pins(store());
}

// One call per leaf: a full scan of 60 keys in leaves of at most 6 takes at least 10 calls,
// and never more calls than keys.
TEST_F(BTreeScan, CallsOncePerLeaf) {
    const Scanned all = scan_all(tree(), 0, 1000);
    EXPECT_EQ(all.entries.size(), 60U);
    EXPECT_GE(all.calls, 10U);
    EXPECT_LT(all.calls, all.entries.size());
}

TEST_F(BTreeScan, StopsAfterTheFirstLeaf) {
    std::size_t calls = 0;
    tree().scan(0, 1000, [&calls](std::span<const U64> /*keys*/, std::span<const U64> /*values*/) {
        ++calls;
        return ScanStep::Stop;
    });
    EXPECT_EQ(calls, 1U);
    expect_no_pins(store());
}

// Stopping in the middle of a leaf: the callback stops at the call that holds key 300 (it
// does its own early exit inside the span), and nothing after that call is visited.
TEST_F(BTreeScan, StopsInTheMiddleOfALeaf) {
    std::vector<U64> seen;
    tree().scan(100, 1000, [&seen](std::span<const U64> keys, std::span<const U64> /*values*/) {
        for (const U64 k : keys) {
            seen.push_back(k);
            if (k == 300) {
                return ScanStep::Stop;
            }
        }
        return ScanStep::Continue;
    });
    ASSERT_FALSE(seen.empty());
    EXPECT_EQ(seen.front(), 100U);
    EXPECT_EQ(seen.back(), 300U);
    EXPECT_EQ(seen.size(), 21U);
    expect_no_pins(store());
}

TEST(BTreeScanEmpty, EmptyTreeNeverCalls) {
    Store store{1};
    const Tree tree = Tree::create(store);
    EXPECT_EQ(scan_all(tree, 0, 1000).calls, 0U);
    expect_no_pins(store);
}

// The leaf is pinned during the callback, and only that one.
TEST_F(BTreeScan, ExactlyOnePinDuringTheCallback) {
    const Store& s = store();
    tree().scan(0, 1000, [&s](std::span<const U64> /*keys*/, std::span<const U64> /*values*/) {
        EXPECT_EQ(s.pinned_count(), 1U);
    });
}

// A callback that breaks the rule: it overwrites a value while the scan holds the leaf.
// Only the death test below uses it, and release builds skip that test.
[[maybe_unused]] void scan_and_modify(Tree& tree) {
    tree.scan(0, 100, [&tree](std::span<const U64> keys, std::span<const U64> /*values*/) {
        (void)tree.insert_or_assign(keys.front(), 0);
    });
}

[[maybe_unused]] void scan_modify_and_stop(Tree& tree) {
    tree.scan(0, 10, [&tree](std::span<const U64> keys, std::span<const U64> /*values*/) {
        (void)tree.insert_or_assign(keys.front(), 0);
        return bptree::ScanStep::Stop;
    });
}

TEST(BTreeScanDeathTest, ModifyingTheTreeInTheCallbackDies) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    Tree tree = Tree::create(store);
    (void)tree.insert(1, 1);
    (void)tree.insert(2, 2);
    EXPECT_DEATH(scan_and_modify(tree), "callback modified the tree");
#endif
}

// The same check when the modifying callback also asks to stop: the check must not be skipped
// on the Stop path.
TEST(BTreeScanDeathTest, ModifyingTheTreeAndStoppingDies) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    Tree tree = Tree::create(store);
    (void)tree.insert(1, 1);
    (void)tree.insert(2, 2);
    EXPECT_DEATH(scan_modify_and_stop(tree), "callback modified the tree");
#endif
}

}  // namespace
