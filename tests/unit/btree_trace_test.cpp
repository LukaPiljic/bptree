//
// Created by luka-piljic on 17/12/2026.
//

// The observer hook (trace.hpp): the tree reports exactly the structural changes it makes,
// in order, and nothing for a no-op. EventsAccountForPages ties the events to the page
// count, so an event that is missing or emitted twice fails here instead of showing a wrong
// animation in the visualizer.

#include <gtest/gtest.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/trace.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <type_traits>
#include <vector>

namespace {

using U64 = std::uint64_t;
using bptree::MergePolicy;
using bptree::NoopObserver;
using bptree::PageId;
using bptree::TraceKind;
using Event = bptree::TraceEvent<U64>;
using Store = bptree::InMemoryPageStore<128>;

struct RecordingObserver {
    std::vector<Event> events;
    void on_event(const Event& e) { events.push_back(e); }
};

using Tree = bptree::BTree<U64, U64, std::less<>, 128, Store, RecordingObserver>;

// ---- zero cost ----------------------------------------------------------------------------

// The layout of BTree before the hook: the store pointer, the meta page id, and (debug only)
// the modification counter. Compare and NoopObserver are empty and take no bytes.
#ifdef NDEBUG
constexpr std::size_t kTreeSizeBeforeTheHook = sizeof(Store*) + sizeof(PageId);
#else
constexpr std::size_t kTreeSizeBeforeTheHook = sizeof(Store*) + sizeof(PageId) + sizeof(U64);
#endif

TEST(BTreeTraceCost, NoopObserverCostsNothing) {
    static_assert(std::is_empty_v<NoopObserver>);
    static_assert(sizeof(bptree::BTree<U64, U64, std::less<>, 128, Store, NoopObserver>) ==
                  kTreeSizeBeforeTheHook);
    static_assert(
        std::is_same_v<bptree::BTree<U64, U64, std::less<>, 128>::observer_type, NoopObserver>);
    SUCCEED();
}

static_assert(bptree::TreeObserver<RecordingObserver, U64>);
static_assert(bptree::TreeObserver<NoopObserver, U64>);

// ---- helpers ------------------------------------------------------------------------------

std::vector<TraceKind> kinds(const std::vector<Event>& events) {
    std::vector<TraceKind> out;
    out.reserve(events.size());
    for (const Event& e : events) {
        out.push_back(e.kind);
    }
    return out;
}

// The structural events only: Descend left out.
std::vector<TraceKind> changes(const std::vector<Event>& events) {
    std::vector<TraceKind> out;
    for (const Event& e : events) {
        if (e.kind != TraceKind::Descend) {
            out.push_back(e.kind);
        }
    }
    return out;
}

std::size_t count(const std::vector<Event>& events, TraceKind kind) {
    return static_cast<std::size_t>(
        std::ranges::count_if(events, [kind](const Event& e) { return e.kind == kind; }));
}

class BTreeTrace : public ::testing::Test {
   protected:
    Tree& tree() { return tree_; }
    std::vector<Event>& events() { return tree_.observer().events; }

    void insert_range(U64 first, U64 last) {
        for (U64 k = first; k <= last; ++k) {
            ASSERT_TRUE(tree_.insert(k, k));
        }
    }

   private:
    Store store_{1};
    Tree tree_ = Tree::create(store_);
};

// ---- insert -------------------------------------------------------------------------------

TEST_F(BTreeTrace, FirstInsertIsDescendThenLeafInsert) {
    ASSERT_TRUE(tree().insert(1, 1));
    ASSERT_EQ(kinds(events()), (std::vector{TraceKind::Descend, TraceKind::LeafInsert}));
    const PageId root = tree().root_id();
    EXPECT_EQ(events().at(0).page, root);
    EXPECT_EQ(events().at(1).page, root);
    EXPECT_EQ(events().at(1).key, 1U);
    EXPECT_FALSE(events().at(1).other.valid());
}

// 128-byte pages: leaf capacity 6. The 7th key overflows the root leaf; 7 entries split 4 | 3,
// so 5 is the first key of the right half and is copied up into a new root.
TEST_F(BTreeTrace, SeventhInsertSplitsRootLeaf) {
    insert_range(1, 6);
    const PageId old_root = tree().root_id();
    events().clear();

    ASSERT_TRUE(tree().insert(7, 7));
    ASSERT_EQ(kinds(events()),
              (std::vector{TraceKind::Descend, TraceKind::LeafSplit, TraceKind::NewRoot}));
    const Event& split = events().at(1);
    EXPECT_EQ(split.page, old_root);
    EXPECT_TRUE(split.other.valid());
    EXPECT_NE(split.other, old_root);
    EXPECT_EQ(split.key, 5U);
    const Event& root = events().at(2);
    EXPECT_EQ(root.page, tree().root_id());
    EXPECT_EQ(root.key, 5U);
    EXPECT_EQ(tree().height(), 2U);
}

TEST_F(BTreeTrace, InnerSplitMovesKeyUp) {
    U64 k = 1;
    while (tree().height() < 3) {
        events().clear();
        ASSERT_TRUE(tree().insert(k, k));
        ++k;
    }
    ASSERT_EQ(changes(events()),
              (std::vector{TraceKind::LeafSplit, TraceKind::InnerSplit, TraceKind::NewRoot}));
    // One Descend per level of the tree before the insert (height 2).
    EXPECT_EQ(count(events(), TraceKind::Descend), 2U);
    const Event& inner = events().at(3);
    ASSERT_EQ(inner.kind, TraceKind::InnerSplit);
    // The moved-up key is in the new root and in neither half (moved, not copied).
    EXPECT_EQ(events().at(4).key, inner.key);
    tree().validate();
}

TEST_F(BTreeTrace, DuplicateInsertEmitsNoChange) {
    insert_range(1, 20);
    events().clear();
    EXPECT_FALSE(tree().insert(7, 70));
    EXPECT_TRUE(changes(events()).empty());
    EXPECT_EQ(count(events(), TraceKind::Descend), tree().height());
}

TEST_F(BTreeTrace, OverwriteIsLeafUpdate) {
    insert_range(1, 3);
    events().clear();
    EXPECT_FALSE(tree().insert_or_assign(2, 20));
    EXPECT_EQ(changes(events()), (std::vector{TraceKind::LeafUpdate}));
    EXPECT_EQ(events().back().key, 2U);
}

TEST_F(BTreeTrace, LookupsEmitNothing) {
    insert_range(1, 20);
    events().clear();
    EXPECT_TRUE(tree().contains(5));
    EXPECT_EQ(tree().lower_bound(6).key(), 6U);
    for ([[maybe_unused]] const auto& entry : tree()) {
    }
    tree().validate();
    (void)tree().stats();
    EXPECT_TRUE(events().empty());
}

// ---- erase --------------------------------------------------------------------------------

TEST_F(BTreeTrace, EraseAbsentEmitsNoChange) {
    insert_range(1, 20);
    events().clear();
    EXPECT_FALSE(tree().erase(99));
    EXPECT_TRUE(changes(events()).empty());
    EXPECT_EQ(count(events(), TraceKind::Descend), tree().height());
}

TEST_F(BTreeTrace, EraseInPlaceIsLeafErase) {
    insert_range(1, 5);
    events().clear();
    ASSERT_TRUE(tree().erase(3));
    EXPECT_EQ(kinds(events()), (std::vector{TraceKind::Descend, TraceKind::LeafErase}));
    EXPECT_EQ(events().back().key, 3U);
}

// Leaves [1 2 3 4] [5 6 7] under root (5). Erasing 7 leaves the right leaf at 2 < kMinFill 3;
// the left one has 4 and lends: BorrowFromLeft. Erasing 6 then finds no lender (3 and 2), so
// the two leaves merge, the root loses its only separator and collapses.
TEST_F(BTreeTrace, RootCollapseOnLastMerge) {
    insert_range(1, 7);
    const PageId root = tree().root_id();
    events().clear();

    ASSERT_TRUE(tree().erase(7));
    ASSERT_EQ(changes(events()), (std::vector{TraceKind::LeafErase, TraceKind::BorrowFromLeft}));
    const Event& borrow = events().back();
    EXPECT_EQ(borrow.key, 4U);  // 1 2 3 | 4 5 6: the new separator is 4
    events().clear();

    ASSERT_TRUE(tree().erase(6));
    ASSERT_EQ(changes(events()),
              (std::vector{TraceKind::LeafErase, TraceKind::MergeLeaves, TraceKind::PageFree,
                           TraceKind::RootCollapse, TraceKind::PageFree}));
    const std::vector<Event> ev(events().begin() + 2, events().end());  // after the 2 Descends
    const Event& merge = ev.at(1);
    EXPECT_EQ(ev.at(2).page, merge.other);  // the freed page is the merged-away right leaf
    const Event& collapse = ev.at(3);
    EXPECT_EQ(collapse.page, root);
    EXPECT_EQ(collapse.other, merge.page);  // the survivor becomes the root
    EXPECT_EQ(collapse.other, tree().root_id());
    EXPECT_EQ(ev.at(4).page, root);
    EXPECT_EQ(tree().height(), 1U);
}

// A random drain under Eager uses every rebalancing step at least once.
// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(BTreeTraceDrain, EagerBorrowsAndMerges) {
    Store store{1};
    Tree tree = Tree::create(store, MergePolicy::Eager);
    std::vector<U64> keys(400);
    for (U64 i = 0; i < keys.size(); ++i) {
        keys.at(i) = i;
        ASSERT_TRUE(tree.insert(i, i));
    }
    std::mt19937_64 rng{7};
    std::ranges::shuffle(keys, rng);
    tree.observer().events.clear();
    for (const U64 k : keys) {
        ASSERT_TRUE(tree.erase(k));
    }
    const auto& ev = tree.observer().events;
    EXPECT_GT(count(ev, TraceKind::BorrowFromLeft) + count(ev, TraceKind::BorrowFromRight), 0U);
    EXPECT_GT(count(ev, TraceKind::MergeLeaves), 0U);
    EXPECT_GT(count(ev, TraceKind::MergeInner), 0U);
    EXPECT_GT(count(ev, TraceKind::RootCollapse), 0U);
    // Every merge is followed by the free of the page it merged away.
    for (std::size_t i = 0; i < ev.size(); ++i) {
        if (ev.at(i).kind == TraceKind::MergeLeaves || ev.at(i).kind == TraceKind::MergeInner) {
            ASSERT_LT(i + 1, ev.size());
            EXPECT_EQ(ev.at(i + 1).kind, TraceKind::PageFree);
            EXPECT_EQ(ev.at(i + 1).page, ev.at(i).other);
        }
    }
}

// Under OnlyWhenEmpty nothing is ever borrowed, and a leaf leaves the tree only when its own
// last key was erased in the same operation.
// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(BTreeTraceDrain, OnlyWhenEmptyNeverBorrows) {
    Store store{1};
    Tree tree = Tree::create(store, MergePolicy::OnlyWhenEmpty);
    std::vector<U64> keys(400);
    for (U64 i = 0; i < keys.size(); ++i) {
        keys.at(i) = i;
        ASSERT_TRUE(tree.insert(i, i));
    }
    std::mt19937_64 rng{11};
    std::ranges::shuffle(keys, rng);
    std::size_t merges = 0;
    for (const U64 k : keys) {
        tree.observer().events.clear();
        ASSERT_TRUE(tree.erase(k));
        const auto& ev = tree.observer().events;
        EXPECT_EQ(count(ev, TraceKind::BorrowFromLeft), 0U);
        EXPECT_EQ(count(ev, TraceKind::BorrowFromRight), 0U);
        PageId erased_from;
        for (const Event& e : ev) {
            if (e.kind == TraceKind::LeafErase) {
                erased_from = e.page;
            }
            if (e.kind == TraceKind::MergeLeaves) {
                ++merges;
                EXPECT_EQ(e.other, erased_from) << "a leaf left the tree that was not emptied";
            }
        }
    }
    EXPECT_GT(merges, 0U);
    EXPECT_EQ(tree.height(), 1U);
}

// ---- page accounting ----------------------------------------------------------------------

// Every page that enters the tree comes from a split or a new root, every page that leaves it
// is announced by a merge or a root collapse and then freed. So after every operation:
//   tree pages == 1 + LeafSplit + InnerSplit + NewRoot - MergeLeaves - MergeInner - RootCollapse
//              == 1 + LeafSplit + InnerSplit + NewRoot - PageFree
class BTreeTracePages : public ::testing::TestWithParam<MergePolicy> {};

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST_P(BTreeTracePages, EventsAccountForPages) {
    Store store{1};
    Tree tree = Tree::create(store, GetParam());
    std::mt19937_64 rng{2026};
    std::uniform_int_distribution<U64> key{0, 1500};
    std::bernoulli_distribution do_insert{0.55};
    std::map<TraceKind, std::int64_t> n;

    for (int op = 0; op < 10'000; ++op) {
        tree.observer().events.clear();
        const U64 k = key(rng);
        if (do_insert(rng)) {
            (void)tree.insert(k, k);
        } else {
            (void)tree.erase(k);
        }
        for (const Event& e : tree.observer().events) {
            ++n[e.kind];
        }
        const std::int64_t grown =
            1 + n[TraceKind::LeafSplit] + n[TraceKind::InnerSplit] + n[TraceKind::NewRoot];
        const std::int64_t by_merges = grown - n[TraceKind::MergeLeaves] -
                                       n[TraceKind::MergeInner] - n[TraceKind::RootCollapse];
        const std::int64_t by_frees = grown - n[TraceKind::PageFree];
        const auto stats = tree.stats();
        const auto pages = static_cast<std::int64_t>(stats.leaf_count + stats.inner_count);
        ASSERT_EQ(pages, by_merges) << "after op " << op;
        ASSERT_EQ(pages, by_frees) << "after op " << op;
    }
    EXPECT_GT(n[TraceKind::MergeLeaves], 0);
    EXPECT_GT(n[TraceKind::RootCollapse] + n[TraceKind::NewRoot], 0);
}

INSTANTIATE_TEST_SUITE_P(Policies, BTreeTracePages,
                         ::testing::Values(MergePolicy::Eager, MergePolicy::OnlyWhenEmpty),
                         [](const ::testing::TestParamInfo<MergePolicy>& param_info) {
                             return param_info.param == MergePolicy::Eager ? "Eager"
                                                                           : "OnlyWhenEmpty";
                         });

}  // namespace
