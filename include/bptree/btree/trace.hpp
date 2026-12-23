//
// Created by luka-piljic on 17/12/2026.
//

#pragma once

// Trace events: what the tree reports at every structural change, through an observer that is
// a compile-time policy (like Compare). The default NoopObserver is empty and the tree skips
// every call to it with `if constexpr`, so a tree without an observer has the same size and
// the same code as before. Tools that want to watch the tree (tools/viz, tests) pass their
// own observer type as the last template parameter of BTree.
//
// The tree never knows who listens: nothing here writes JSON or knows about a browser.

#include <bptree/common/types.hpp>
#include <concepts>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

namespace bptree {

// One kind per structural step. Every event is emitted AFTER its step has written its pages,
// so a snapshot taken inside on_event shows the result of the step, not the state before it.
// One exception: under MergePolicy::OnlyWhenEmpty, MergeLeaves and MergeInner without a key
// (an empty node taken out of the tree) and the PageFree that follows are emitted before the
// parent drops its pointer to the node, so those snapshots still show that pointer. When the
// parent empties too, it goes in the same way one level up.
//
//   kind             page                  other                       key
//   Descend          page fixed going down -                           the key searched for
//   LeafInsert       the leaf              -                           the inserted key
//   LeafUpdate       the leaf              -                           the overwritten key
//   LeafErase        the leaf              -                           the erased key
//   LeafSplit        left half (old page)  right half (new page)       separator, COPIED up
//   InnerSplit       left half (old page)  right half (new page)       separator, MOVED up
//   NewRoot          the new root          -                           its one separator
//   BorrowFromLeft   underflowing node     left sibling that lent      new separator in parent
//   BorrowFromRight  underflowing node     right sibling that lent     new separator in parent
//   MergeLeaves      surviving page        page about to be freed      separator dropped
//   MergeInner       surviving page        page about to be freed      separator pulled down
//   RootCollapse     old root              new root (its only child)   -
//   PageFree         the freed page        -                           -
//
// Under MergePolicy::OnlyWhenEmpty an empty leaf leaves the tree without a real merge: it is
// reported as MergeLeaves with page = its parent and other = the empty leaf (no key), and an
// inner node that loses its last child the same way as MergeInner. So under both policies
// every page that leaves the tree is announced by exactly one Merge* or RootCollapse event,
// followed by one PageFree.
//
// A leaf split inserts the new key and splits in one step, so an insert that splits reports
// LeafSplit and no LeafInsert. A no-op (duplicate insert, erase of an absent key) reports
// only its Descend events.
enum class TraceKind : std::uint8_t {
    Descend,
    LeafInsert,
    LeafUpdate,
    LeafErase,
    LeafSplit,
    InnerSplit,
    NewRoot,
    BorrowFromLeft,
    BorrowFromRight,
    MergeLeaves,
    MergeInner,
    RootCollapse,
    PageFree,
};

// The names the JSON of tools/viz uses, and the JavaScript side matches on.
[[nodiscard]] constexpr std::string_view to_string(TraceKind kind) noexcept {
    switch (kind) {
        case TraceKind::Descend:
            return "Descend";
        case TraceKind::LeafInsert:
            return "LeafInsert";
        case TraceKind::LeafUpdate:
            return "LeafUpdate";
        case TraceKind::LeafErase:
            return "LeafErase";
        case TraceKind::LeafSplit:
            return "LeafSplit";
        case TraceKind::InnerSplit:
            return "InnerSplit";
        case TraceKind::NewRoot:
            return "NewRoot";
        case TraceKind::BorrowFromLeft:
            return "BorrowFromLeft";
        case TraceKind::BorrowFromRight:
            return "BorrowFromRight";
        case TraceKind::MergeLeaves:
            return "MergeLeaves";
        case TraceKind::MergeInner:
            return "MergeInner";
        case TraceKind::RootCollapse:
            return "RootCollapse";
        case TraceKind::PageFree:
            return "PageFree";
    }
    return "Unknown";
}

template <class Key>
struct TraceEvent {
    TraceKind kind = TraceKind::Descend;
    PageId page;             // the node that changed
    PageId other;            // the second node involved, invalid if none (see the table above)
    std::optional<Key> key;  // the key that moved or was searched for
};

template <class O, class Key>
concept TreeObserver = requires(O& o, const TraceEvent<Key>& e) { o.on_event(e); };

// The default: does nothing and takes no space ([[no_unique_address]] in BTree). The tree
// does not even build the events for it.
struct NoopObserver {
    template <class Key>
    void on_event(const TraceEvent<Key>& /*event*/) noexcept {}
};

static_assert(std::is_empty_v<NoopObserver>);

}  // namespace bptree
