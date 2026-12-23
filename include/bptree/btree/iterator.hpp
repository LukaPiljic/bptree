//
// Created by luka-piljic on 16/12/2026.
//

#pragma once

#include <bptree/btree/node_view.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page_guard.hpp>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>

namespace bptree {

namespace detail {
// What operator-> returns. *it is a prvalue (a pair by value), and -> needs something with an
// address: the proxy holds the pair, and its own -> points into itself. It lives until the
// end of the full expression, so it->first is fine, a pointer kept from it-> is not.
template <typename T>
struct ArrowProxy {
    T value;
    [[nodiscard]] const T* operator->() const noexcept { return &value; }
};
}  // namespace detail

// ---- Invalidation rules -------------------------------------------------------------------
//
//  1. Any insert, insert_or_assign or erase on the tree invalidates ALL of its iterators,
//     end() included. Stricter than std::map: entries shift inside a page on every insert and
//     erase, and splits and merges move them to other pages, so no position survives.
//  2. Invalidated means: destroy it, or assign a fresh iterator to it. Nothing else, not even
//     ==. Debug builds check this: the tree counts its modifications, every iterator
//     remembers the count it was made at, and *, ->, ++, -- and == assert it is unchanged.
//  3. Iterators must be DESTROYED before the modification, not only left unused: a live
//     iterator keeps its leaf pinned, and an erase that merges that leaf away would free a
//     pinned page (free_node asserts). With latches a pinned leaf is also a held latch, and a
//     writer that wants the same leaf would wait for itself.
//  4. Moving the tree object invalidates its iterators too: they point at the tree.
//
// To erase while scanning, collect the keys first, then erase them (no it = erase(it)).
//
// ---------------------------------------------------------------------------------------------
//
// Iterator over a BTree, in key order: one leaf guard plus a slot index (see
// docs/03-iterators.md).
//
// The guard keeps the current leaf fixed in Mode::Read while the iterator stands on it, so
// the iterator holds a page, not a pointer: crossing into the next leaf move-assigns the
// guard, which unfixes the old leaf. Exactly one page is fixed per live
// iterator, none for end().
//
// Dereferencing returns a std::pair<Key, Value> BY VALUE (ADR 0003). A reference into the page
// can't be handed out: after ++ the old leaf may be unfixed, and in a buffer pool its frame may
// then hold another page. The iterator is a constant iterator, like std::set's: values change
// through insert_or_assign, never through *it.
//
// Copies fix the same leaf a second time (guards are move-only), so the iterator is copyable
// and models std::forward_iterator (ADR 0002). Moves are noexcept and steal the guard.
template <typename Tree>
class RangeSentinel;  // range.hpp

template <typename Tree>
class BTreeIterator {
    using Key = typename Tree::key_type;
    using Value = typename Tree::mapped_type;
    using Store = typename Tree::store_type;
    using Guard = typename Store::Guard;
    using Leaf = typename Tree::Leaf;

   public:
    using value_type = std::pair<Key, Value>;
    using reference = value_type;  // a prvalue: *it builds the pair
    // What operator-> returns. std::reverse_iterator's -> returns iterator_traits::pointer,
    // which would be void without this, and rbegin()->first would not compile.
    using pointer = detail::ArrowProxy<value_type>;
    using difference_type = std::ptrdiff_t;
    // C++20 sees a bidirectional iterator (-- walks prev_leaf). The C++17 category must say
    // input: a legacy forward iterator needs `reference` to be a real value_type&, and *it
    // here is a prvalue (the same as std::views::iota's iterator).
    // So step backwards with --it, std::ranges::prev or std::ranges::advance. std::prev and
    // std::advance with a negative count read the C++17 category, take the input-iterator
    // path and never move back: libstdc++ asserts n >= 0 there or loops on ++.
    using iterator_concept = std::bidirectional_iterator_tag;
    using iterator_category = std::input_iterator_tag;

    // A singular iterator: equal to end(), not dereferenceable.
    BTreeIterator() noexcept = default;

    // Pins the leaf a second time: the copy needs its own guard.
    BTreeIterator(const BTreeIterator& other)
        : tree_{other.tree_},
          leaf_{other.refix()},
          slot_{other.slot_}
#ifndef NDEBUG
          ,
          stamp_{other.stamp_}
#endif
    {
    }

    BTreeIterator& operator=(const BTreeIterator& other) {
        if (this != &other) {
            leaf_ = other.refix();  // unfixes our old leaf, if any
            tree_ = other.tree_;
            slot_ = other.slot_;
#ifndef NDEBUG
            stamp_ = other.stamp_;
#endif
        }
        return *this;
    }

    BTreeIterator(BTreeIterator&&) noexcept = default;
    BTreeIterator& operator=(BTreeIterator&&) noexcept = default;
    ~BTreeIterator() = default;

    [[nodiscard]] value_type operator*() const {
        const Leaf* leaf = current();
        return value_type{leaf->keys.at(slot_), leaf->values.at(slot_)};
    }

    [[nodiscard]] pointer operator->() const { return {**this}; }

    // True for end() (and a singular iterator): no page is fixed.
    [[nodiscard]] bool is_end() const noexcept { return !leaf_.valid(); }

    // The key alone, without building the pair: what range()'s sentinel compares against hi.
    [[nodiscard]] Key key() const { return current()->keys.at(slot_); }
    [[nodiscard]] Value value() const { return current()->values.at(slot_); }

    BTreeIterator& operator++() {
        check_not_invalidated();
        BPTREE_ASSERT(leaf_.valid(), "++ on end()");
        ++slot_;
        skip_forward();
        return *this;
    }

    // Returns the old position, which is a copy: one more fix for a moment. Prefer ++it.
    BTreeIterator operator++(int) {
        BTreeIterator old = *this;
        ++*this;
        return old;
    }

    // One key back. From end() that is the largest key: a descent along the rightmost path
    // (children[count] at every level), which is why the iterator keeps a pointer to its tree
    // and not only the current guard. At slot 0 it reads prev_leaf and moves the guard there,
    // skipping empty leaves like ++ does. -- on begin() (or on end() of an empty tree) is a
    // precondition violation, asserted in debug builds.
    BTreeIterator& operator--() {
        check_not_invalidated();
        if (!leaf_.valid()) {
            BPTREE_ASSERT(tree_ != nullptr, "-- on a singular iterator");
            leaf_ = tree_->rightmost_leaf();
            slot_ = as_leaf<Key, Value>(leaf_.bytes())->header.count;
        }
        while (slot_ == 0) {
            const PageId prev = as_leaf<Key, Value>(leaf_.bytes())->header.prev_leaf;
            BPTREE_ASSERT(prev.valid(), "-- on begin()");
            leaf_ = tree_->store_->fix(prev, Mode::Read);  // fix prev, then unfix the old leaf
            slot_ = as_leaf<Key, Value>(leaf_.bytes())->header.count;
        }
        --slot_;
        return *this;
    }

    BTreeIterator operator--(int) {
        BTreeIterator old = *this;
        --*this;
        return old;
    }

    // Two end iterators are equal; otherwise the same page and the same slot. Pages are
    // compared by PageId, never by address: in a buffer pool one page can sit in different frames
    // over time, and one frame holds different pages.
    [[nodiscard]] friend bool operator==(const BTreeIterator& a, const BTreeIterator& b) noexcept {
        a.check_not_invalidated();
        b.check_not_invalidated();
        if (!a.leaf_.valid() || !b.leaf_.valid()) {
            return a.leaf_.valid() == b.leaf_.valid();
        }
        return a.leaf_.id() == b.leaf_.id() && a.slot_ == b.slot_;
    }

   private:
    friend Tree;
    friend RangeSentinel<Tree>;  // compares it.key() with the tree's comparator

    // end() of `tree`: no page fixed.
    explicit BTreeIterator(const Tree& tree) noexcept : tree_{&tree} { take_stamp(); }

    // Takes over a guard on a leaf and a slot in it. The slot may equal the leaf's count (one
    // past its last key), and the leaf may be empty: the iterator then moves on to the first
    // key of a later leaf, or becomes end().
    BTreeIterator(const Tree& tree, Guard leaf, std::size_t slot)
        : tree_{&tree}, leaf_{std::move(leaf)}, slot_{slot} {
        take_stamp();
        skip_forward();
    }

    // Debug only (see the rules above): remember the tree's modification count, and check it
    // on every use. A singular iterator (no tree) has nothing to check.
    void take_stamp() noexcept {
#ifndef NDEBUG
        stamp_ = tree_->modifications_;
#endif
    }

    void check_not_invalidated() const noexcept {
#ifndef NDEBUG  // BPTREE_ASSERT still names its condition in release (in sizeof): no stamp_ there
        BPTREE_ASSERT(tree_ == nullptr || stamp_ == tree_->modifications_,
                      "iterator used after the tree was modified: insert, insert_or_assign and "
                      "erase invalidate all iterators (see iterator.hpp)");
#endif
    }

    [[nodiscard]] const Leaf* current() const {
        check_not_invalidated();
        BPTREE_ASSERT(leaf_.valid(), "dereference of end()");
        const Leaf* leaf = as_leaf<Key, Value>(leaf_.bytes());
        BPTREE_ASSERT(slot_ < leaf->header.count, "iterator slot past the leaf's last key");
        return leaf;
    }

    [[nodiscard]] Guard refix() const {
        if (!leaf_.valid()) {
            return Guard{};
        }
        return tree_->store_->fix(leaf_.id(), Mode::Read);
    }

    // While the slot is past the leaf's last key, go to the next leaf, slot 0. A loop, not an
    // if: a leaf may be empty (no merge policy leaves one today, but a future one could), and
    // iteration must not depend on that. Past the last leaf the iterator becomes end().
    void skip_forward() {
        while (leaf_.valid()) {
            const Leaf* leaf = as_leaf<Key, Value>(leaf_.bytes());
            if (slot_ < leaf->header.count) {
                return;
            }
            // Read the link BEFORE the guard moves on: the old page is unfixed by the
            // move-assignment, and reading it afterwards would be a use-after-unfix.
            const PageId next = leaf->header.next_leaf;
            slot_ = 0;
            if (!next.valid()) {
                leaf_ = Guard{};
                return;
            }
            leaf_ = tree_->store_->fix(next, Mode::Read);  // fix next, then unfix the old leaf
        }
    }

    const Tree* tree_ = nullptr;
    Guard leaf_;  // empty for end()
    std::size_t slot_ = 0;
#ifndef NDEBUG
    std::uint64_t stamp_ = 0;  // the tree's modification count when this iterator was made
#endif
};

}  // namespace bptree
