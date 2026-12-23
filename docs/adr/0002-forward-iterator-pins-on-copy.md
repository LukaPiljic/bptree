# ADR 0002: A copyable iterator that pins its leaf again on copy

- Status: Accepted
- Date: 2026-12-17
- Source: `include/bptree/btree/iterator.hpp`, see also
  [03-iterators.md](../03-iterators.md)

## Context

An iterator over the tree stands on one entry of one leaf. In this tree a leaf is not an object
in memory that a pointer can name: it is a page, and a page is only safe to read while it is
fixed. The rule is that every fix is owned by a `PageGuard`, a move-only RAII handle that
unfixes on destruction. In a buffer pool a fix also means "this frame may not be evicted", and later a
latch.

So the iterator has to own a guard. The question is what happens when the iterator is copied.
`PageGuard` can't be copied, so the iterator can't be copyable without help, and the C++20
iterator hierarchy splits right there:

- `std::input_iterator` does not need copies. A move-only iterator is a valid input iterator,
  and it would hold exactly one pin.
- `std::forward_iterator` needs `std::copyable` and the multi-pass guarantee: two copies walk
  independently and see the same elements.

What the users of the iterator need:

- `std::ranges` algorithms that are not single-pass: `adjacent_find`, `is_sorted`, `max_element`,
  `search`, `std::views::reverse` and any of them that keep a "best so far" position. All of them
  need a forward (and some a bidirectional) iterator.
- The tests compare against `std::map` and keep positions while walking on.
- `std::reverse_iterator` dereferences a decremented copy of its base iterator
  (`auto tmp = it; return *--tmp;`), so it copies on every access.

## Decision

1. **The iterator is copyable. A copy fixes the same leaf a second time.** The copy constructor
   and copy assignment call `store.fix(leaf_id, Mode::Read)` for their own guard. Two copies are
   two guards, two pins, and each unfixes its own on destruction. A copy is one `fix` (an index
   and a counter increment in the in-memory store, a hash lookup in a buffer pool).
2. **Moves steal the guard and are `noexcept`.** Algorithms that move iterators (and `return it`)
   don't touch the pin count.
3. **The iterator models `std::bidirectional_iterator`** (`--` walks `prev_leaf`),
   so `std::views::reverse` and `std::reverse_iterator` work. `static_assert`s at the end of
   `btree.hpp` hold the tree to it.
4. **`end()` holds no guard.** A copy of `end()` fixes nothing, so `begin() == end()` and the
   usual "compare against end" loops cost no pins.

## Alternatives

| Alternative | How it works | Why not |
|---|---|---|
| Move-only input iterator | The iterator owns its single guard; copying is deleted. | Exactly one pin per iterator, the simplest pin story. But no `std::forward_iterator`: none of the multi-pass algorithms, no `views::reverse`, no `std::reverse_iterator`, and every test that keeps a position needs a second descent. The cost a copy saves is one `fix`, which is cheap. |
| Shared guard | Copies share one guard through a reference count (`shared_ptr<Guard>`). | One pin per leaf however many copies, but it adds a heap allocation per iterator and a second counter next to the store's pin count, and two copies on different leaves still need their own. It does not save anything the store does not already count. |
| No pin, re-descend on every access | The iterator keeps (key, slot) and looks the key up again on each `*` / `++`. | Copyable for free and never stops a writer, but every step is a root-to-leaf descent: a scan becomes O(n log n), and the "position" can silently move when the tree changes. That is a different design (a cursor that revalidates), possibly for a concurrent version, not for this iterator. |

## Consequences

- **Pins grow with copies.** A live iterator pins one leaf; two copies pin it twice. Code that
  keeps many iterators alive (a vector of positions) keeps that many pins. In a buffer pool every pinned
  frame is a frame the buffer pool can't evict, so long-lived iterators reduce the pool size the
  rest of the tree gets. The tests check that every operation leaves no pin behind
  (`tests/support/pins.hpp`).
- **The range view saves the end pin.** `range(lo, hi)` ends in a sentinel that holds `hi`, not
  in a second iterator, so no end leaf is pinned (see `range.hpp`). The view itself keeps its
  begin iterator, though: `subrange::begin()` hands out a copy, so a range-for over `range()`
  holds two pins, the view's on the first leaf and the running iterator's. `scan()` holds one.
- **Reverse iteration pays per element.** `std::reverse_iterator` copies its base on every
  `*`, which is one extra `fix` and `unfix` per element (plus the `--` that crosses back). A
  reverse scan is several times slower per key than a forward one (numbers in
  [docs/03](../03-iterators.md#the-batch-interface-scanlo-hi-callback)), but still faster than a
  forward scan of `std::map`. A native reverse iterator would avoid the copies if that ever
  matters.
- **Iterators must be destroyed before the tree is modified** (iterator.hpp, rule 3), not only
  left unused: an erase that merges a pinned leaf away would free a pinned page. `free_node`
  asserts the page has no other pin. With latches the same pin becomes a latch, and the rule turns
  into "no writer while a reader holds this leaf".
- **Debug builds check use after modification.** The tree counts modifications, every iterator
  remembers the count it was made at, and `*`, `->`, `++`, `--` and `==` assert it.
