//
// Created by luka-piljic on 17/12/2026.
//

// tools/viz: the page snapshot the browser draws, and its JSON. The JSON strings are compared
// whole, so a change of format or of the tree's shape shows up here first.

#include <gtest/gtest.h>

#include <array>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/trace.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <viz/json_writer.hpp>
#include <viz/snapshot.hpp>

namespace {

using U64 = std::uint64_t;
using bptree::PageId;
using bptree::TraceKind;
using Store = bptree::InMemoryPageStore<128>;
using Tree = bptree::BTree<U64, U64, std::less<>, 128>;

bptree::viz::Snapshot snapshot_of(const Store& store, std::span<const PageId> extra = {}) {
    return bptree::viz::take_snapshot<U64, U64, 128>(store, bptree::meta_page_id(1), extra);
}

TEST(VizSnapshot, EmptyTreeJson) {
    Store store{1};
    [[maybe_unused]] const Tree tree = Tree::create(store);  // writes the pages; not used after
    EXPECT_EQ(bptree::viz::to_json(snapshot_of(store)),
              R"({"root":1,"height":1,"size":0,"leaf_capacity":6,"inner_capacity":5,)"
              R"("pages":[{"id":1,"level":0,"keys":[],"next":null,"prev":null}]})");
}

// Keys 1 to 7 on 128-byte pages: the root leaf (page 1) splits 4 | 3 into pages 1 and 2, and
// 5 is copied up into a new root, page 3.
//
//              p3 [ 5 ]
//             /        |
//   p1 [1 2 3 4] <-> p2 [5 6 7]
TEST(VizSnapshot, RootSplitJson) {
    Store store{1};
    Tree tree = Tree::create(store);
    for (U64 k = 1; k <= 7; ++k) {
        ASSERT_TRUE(tree.insert(k, k));
    }
    EXPECT_EQ(bptree::viz::to_json(snapshot_of(store)),
              R"({"root":3,"height":2,"size":7,"leaf_capacity":6,"inner_capacity":5,"pages":[)"
              R"({"id":3,"level":1,"keys":[5],"children":[1,2]},)"
              R"({"id":1,"level":0,"keys":[1,2,3,4],"next":2,"prev":null},)"
              R"({"id":2,"level":0,"keys":[5,6,7],"next":null,"prev":1}]})");
}

// Takes one snapshot at the first InnerSplit, from inside the operation.
struct SnapshotAtInnerSplit {
    const Store* store = nullptr;
    std::optional<bptree::viz::Snapshot> snap;
    PageId right_half;

    void on_event(const bptree::TraceEvent<U64>& e) {
        if (e.kind == TraceKind::InnerSplit && !snap) {
            const std::array extra{e.page, e.other};
            snap = snapshot_of(*store, extra);
            right_half = e.other;
        }
    }
};

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(VizSnapshot, OrphanRightHalfIsIncluded) {
    using WatchedTree = bptree::BTree<U64, U64, std::less<>, 128, Store, SnapshotAtInnerSplit>;
    Store store{1};
    WatchedTree tree =
        WatchedTree::create(store, bptree::MergePolicy::Eager, bptree::SplitPolicy::Half, {},
                            SnapshotAtInnerSplit{&store, {}, {}});
    for (U64 k = 1; tree.height() < 3; ++k) {
        ASSERT_TRUE(tree.insert(k, k));
    }
    const auto& maybe = tree.observer().snap;
    ASSERT_TRUE(maybe.has_value());
    const auto& snap = maybe.value();  // NOLINT(bugprone-unchecked-optional-access): asserted
    const U64 orphan = tree.observer().right_half.page_number();
    const auto* right = snap.find(orphan);
    ASSERT_NE(right, nullptr) << "the new right half is missing from the snapshot";
    EXPECT_GT(right->level, 0U);
    for (const auto& page : snap.pages) {
        for (const U64 child : page.children) {
            EXPECT_NE(child, orphan) << "page " << page.id << " already points at the orphan";
        }
    }
    // Its children are in the snapshot too, though nothing reachable from the root leads there.
    for (const U64 child : right->children) {
        EXPECT_NE(snap.find(child), nullptr) << "child " << child << " of the orphan";
    }
}

// A snapshot mid-operation must survive a parent that still points at a page that was just
// freed (OnlyWhenEmpty removes an empty leaf before it updates the parent).
struct SnapshotEveryEvent {
    const Store* store = nullptr;
    int snapshots = 0;
    void on_event(const bptree::TraceEvent<U64>& e) {
        const std::array extra{e.page, e.other};
        (void)snapshot_of(*store, extra);
        ++snapshots;
    }
};

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(VizSnapshot, SnapshotsDuringADrainSkipFreedPages) {
    using WatchedTree = bptree::BTree<U64, U64, std::less<>, 128, Store, SnapshotEveryEvent>;
    for (const auto policy : {bptree::MergePolicy::Eager, bptree::MergePolicy::OnlyWhenEmpty}) {
        Store store{1};
        WatchedTree tree = WatchedTree::create(store, policy, bptree::SplitPolicy::Half, {},
                                               SnapshotEveryEvent{&store, 0});
        for (U64 k = 0; k < 200; ++k) {
            ASSERT_TRUE(tree.insert((k * 37) % 200, k));
        }
        for (U64 k = 0; k < 200; ++k) {
            ASSERT_TRUE(tree.erase((k * 53) % 200));
        }
        EXPECT_GT(tree.observer().snapshots, 0);
        EXPECT_EQ(snapshot_of(store).pages.size(), 1U);
    }
}

TEST(VizSnapshot, JsonWriterEscapesStrings) {
    bptree::viz::JsonWriter w;
    w.begin_object().key("a\"b").value("x\\y\n").key("n").null().key("t").value(true).end_object();
    EXPECT_EQ(w.str(), R"({"a\"b":"x\\y\u000a","n":null,"t":true})");
}

TEST(VizSnapshotDeathTest, PeekUnallocatedDies) {
#ifdef NDEBUG
    GTEST_SKIP() << "assertions are compiled out in release builds";
#else
    Store store{1};
    const PageId id = store.allocate().id();
    store.free(id);
    EXPECT_DEATH((void)store.peek(id), "not allocated");
    EXPECT_DEATH((void)store.peek(PageId::make(1, 99)), "out of range");
#endif
}

}  // namespace
