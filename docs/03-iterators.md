# Iterators and range scans

How to walk the tree: an iterator in key order, `begin` / `end` / `find` / `lower_bound` /
`upper_bound`, a `range(lo, hi)` view, reverse iteration, and a batch `scan(lo, hi, callback)`
for when the iterator is too slow. This page also covers `stats()` and the fill-factor
experiment that led to a second leaf split policy.

Code: `include/bptree/btree/iterator.hpp` (iterator, invalidation rules), `range.hpp`
(sentinel), `btree.hpp` (`begin` ... `scan`), `stats.hpp`, `split_policy.hpp`.
Decision records: [ADR 0002](adr/0002-forward-iterator-pins-on-copy.md) (copies pin again),
[ADR 0003](adr/0003-dereference-returns-pair-by-value.md) (`*it` is a pair by value).

```cpp
auto tree = bptree::BTree<std::uint64_t, std::uint64_t>::create(store);
// ... inserts ...
for (const auto& [k, v] : tree.range(100, 200)) { /* keys in [100, 200) */ }
for (auto it = tree.rbegin(); it != tree.rend(); ++it) { /* largest first */ }
tree.scan(100, 200, [](std::span<const std::uint64_t> keys, std::span<const std::uint64_t> values) {
    // one call per leaf: the keys and values of that leaf that fall in [100, 200)
});
```

## An iterator is a guard and a slot

The leaves are already a doubly linked list (`next_leaf`, `prev_leaf`), so walking the
tree in order is walking that list. What makes it less trivial than a linked list is that a leaf
is a page: it can only be read while it is fixed, and in a buffer pool a fixed page is a frame that
can't be evicted. So the iterator is:

```cpp
const Tree* tree_;   // to fix the next leaf
PageGuard   leaf_;   // the current leaf, fixed in Read mode; empty for end()
std::size_t slot_;   // the entry within it
```

`++` moves the slot; at the end of the leaf it reads `next_leaf`, fixes that page and
**move-assigns** the new guard over the old one, which unfixes the old leaf. Empty leaves are
skipped in the same loop. Today only the root of an empty tree is one (`OnlyWhenEmpty` takes an
empty leaf out of the tree in the same erase); the loop is there so a future policy that leaves
one behind cannot break iteration. Past the last leaf the guard becomes empty: that is `end()`.

So a live iterator pins **exactly one leaf**, never a whole path: the descent that `begin()` or
`lower_bound()` does to find the leaf unfixes each inner node as it goes. `end()` pins nothing.

`--` is the mirror image along `prev_leaf`, and `--end()` starts from the rightmost leaf. That
makes the iterator bidirectional, so `std::views::reverse`, `std::reverse_iterator`, `rbegin()`
and `rend()` all work.

## Why a copy pins twice

A `PageGuard` is move-only: one guard, one fix, one unfix. A copyable iterator therefore
can't share its guard; the copy constructor calls `fix` on the same page again and owns that
second pin. Two copies on one leaf are two pins, and each releases its own.

The alternative was a move-only iterator: one pin, guaranteed. It would be a
`std::input_iterator` and nothing more: no multi-pass algorithms, no `views::reverse`, no
`std::reverse_iterator`, and every test that keeps a position would need a second descent. A fix
in the in-memory store is an array index and an increment, so the copy is cheap; the cost is
that pins grow with copies, which matters in a buffer pool, where a pinned frame can't be evicted. The full
argument is [ADR 0002](adr/0002-forward-iterator-pins-on-copy.md).

Tests check the pin count after **every** operation (`tests/support/pins.hpp`): the store counts
pinned pages, and `expect_no_pins` lists any page left pinned. While writing the range tests it
flagged a test that still held a view at the check (the view owns its begin iterator, so it is a
pin), which is why `range.hpp` documents that a view pins one leaf for as long as it lives.

## Forward, bidirectional, and "input" for C++17

`*it` returns `std::pair<Key, Value>` **by value** ([ADR 0003](adr/0003-dereference-returns-pair-by-value.md)).
There is no pair object in the page to point at: keys and values sit in separate arrays, and
any address into the page is only good until the next `++` unfixes it. The pair is two 8-byte
copies for the trees here.

C++20's iterator concepts allow a prvalue `reference`, so the iterator models
`std::bidirectional_iterator` (`static_assert`ed at the end of `btree.hpp`). The C++17 forward
iterator requirements say `reference` must be `value_type&`, so the legacy
`iterator_category` is honestly `input_iterator_tag`, the same as `std::views::iota`'s iterator.
`std::ranges` algorithms read `iterator_concept` and see the full bidirectional iterator.

One consequence to know: to step backwards, use `--it`, `std::ranges::prev(it)` or
`std::ranges::advance(it, -n)`. The legacy `std::prev(it)` and `std::advance(it, -n)` read
`iterator_category`, take the input-iterator path and never move back: with libstdc++ they
stop on an assertion in debug builds and loop in release builds.

`it->first` works through a small proxy that holds the pair; `it.key()` and `it.value()` read
one field without building the pair.

## Lookups that return positions

| Call | Lands on |
|---|---|
| `begin()` | the first entry: descend through `children[0]` |
| `lower_bound(k)` | the first entry with key `>= k` |
| `upper_bound(k)` | the first entry with key `> k` |
| `find(k)` | `lower_bound(k)` if its key is `k`, else `end()` |

All four descend once, then search the leaf (`lower_bound_slot` / `upper_bound_slot`). If the
slot is past the leaf's last entry, the iterator's constructor moves to the next leaf. That
happens when `k` is larger than everything in the leaf but smaller than the separator above
it, for instance because the key the separator was copied from has been erased since. The
bounds test erases the first key of every leaf to make separators name deleted keys, then
compares every probe against `std::map`.

## `range(lo, hi)`: a sentinel, not a second iterator

`range(lo, hi)` returns a `std::ranges::subrange<iterator, RangeSentinel>`. The sentinel holds
`hi` and is equal to an iterator once that iterator is at `end()` or at a key `>= hi`, so the
range is the half-open `[lo, hi)`. It is a `std::ranges::view`, and `range(lo, lo)` is empty.
The view keeps its begin iterator and a range-for walks a copy of it, so a loop over `range()`
holds two pins: the first leaf (the view's) and the current one. `scan()` holds one.

Why not `subrange(lower_bound(lo), lower_bound(hi))`: that end iterator would be a second
descent and a second pinned leaf for the whole scan. The sentinel costs one comparison per step
(`it.key() < hi`, no pair built). The price is that begin and end have different types, so the
view is not a `common_range` and `views::reverse` can't reverse it. A partial reverse scan
builds the two iterators itself and takes the second pin, which is what the REPL's `rscan` does:

```cpp
const auto first = tree.lower_bound(lo);
for (auto it = tree.lower_bound(hi); it != first;) { --it; /* it.key(), it.value() */ }
```

## Invalidation rules and the debug modification counter

The rules are stricter than `std::map`'s, because positions here are (page, slot) pairs, and
both move all the time:

1. **Any** `insert`, `insert_or_assign` or `erase` invalidates **all** iterators of the tree,
   `end()` included. Entries shift inside a page on every insert and erase, and splits and merges
   move them to other pages, so no position survives.
2. An invalidated iterator may only be destroyed or assigned a fresh iterator. Not even `==`.
3. Iterators (and range views) must be **destroyed** before the modification, not just left
   unused: a live iterator pins its leaf, and an erase that merges that leaf away would free a
   pinned page. With latches that pin is also a latch, and the writer would wait for itself.
4. Moving the tree object invalidates its iterators too.

There is no `it = erase(it)`. To erase while scanning, collect the keys, end the scan, then erase.

Rule 2 is checked in debug builds. The tree has a modification counter (under `#ifndef NDEBUG`,
so release builds don't carry it), bumped by every successful insert or erase and by every
`insert_or_assign`. Each iterator stamps the count when it is made; `*`, `->`, `++`, `--` and
`==` assert that it has not changed:

```
iterator used after the tree was modified: insert, insert_or_assign and erase invalidate all iterators (see iterator.hpp)
```

Rule 3 is checked in the one case where breaking it corrupts the tree: `free_node` asserts that
the page it frees has no other pin. It never fired in the erase suites, so erase never frees a
page it still holds a second guard on. A live iterator across a modification that does not free
its leaf is caught only when it is used (rule 2). Death tests cover both checks.

In release builds neither rule is checked. A stale iterator then reads whatever its page holds
now, possibly a page already on the free list or reused, and gives wrong entries without a word.

The counter and the stamp exist only without `NDEBUG`, so `BTree` and its iterator have a
different size in debug and release builds. All translation units of a program must agree on
`NDEBUG`; mixing them (a release program with a debug-built library that passes trees or
iterators across) breaks the one-definition rule.

## The batch interface: `scan(lo, hi, callback)`

`scan` calls `f(std::span<const Key> keys, std::span<const Value> values)` once per leaf, with
the part of that leaf that falls in `[lo, hi)`. The spans point into the fixed page and are
valid only during the call. The callback may return `ScanStep::Stop` to end early (or `void` to
always go on), and must not modify the tree; debug builds assert it.

What it saves compared with the iterator, per key: building the pair, the bounds check against
`hi`, the slot and leaf-end checks of `++`, and the debug stamp check. Per leaf it does one
comparison (is the last key `>= hi`?) and a binary search only in the last leaf. The values
arrive as a contiguous span, so a sum over them vectorizes.

Measured (median ns per key scanned, 10 repetitions, full setup in
[bench/README.md](../bench/README.md)):

| Tree size | Scan length | iterator | `scan(callback)` | reverse iterator | `std::map` |
|---|---|---|---|---|---|
| 10^5 | 10,000 | 0.39 | **0.17** | 3.02 | 14.6 |
| 10^6 | 10,000 | 0.91 | **0.46** | 3.34 | 103 |
| 10^7 | 10,000 | 2.11 | **1.20** | – | 138 |
| 10^6 | 100 | 2.82 | 2.76 | 7.12 | 100 |
| 10^7 | 100 | 6.02 | 5.86 | – | 149 |

For long scans the batch interface is about twice as fast as the iterator. For short scans it
makes no difference: one root-to-leaf descent and a cold leaf or two cost more than the 100
steps. The reverse iterator pays for `std::reverse_iterator`'s copy on every `*`, which fixes
the leaf once more per element (ADR 0002).

The iterator is still the default: it composes with `std::ranges`, it can stop anywhere, and it
can be kept. `scan` is for the inner loops of aggregations.

## `stats()`

`tree.stats()` walks the tree level by level and returns a `TreeStats`: height, number of
keys, nodes, entries, average and minimum fill per level, leaf and inner node counts, pages on
the free list, bytes used (every page the tree holds × page size) and bytes per key. It prints
like this (`fill 300 asc` on 256-byte pages, from the REPL):

```
height 3, 300 keys, 37 leaves, 5 inner, 0 free pages, 11008 bytes (36.7 per key), page 256 B
  level 2: 1 nodes, 3 entries, fill avg 23.1% min 23.1%
  level 1: 4 nodes, 33 entries, fill avg 63.5% min 53.8%
  level 0 (leaves): 37 nodes, 300 entries, fill avg 57.9% min 57.1%
```

The fill-factor experiment, the REPL and the memory column of the benchmarks all use it.

## Fill factor and the uneven rightmost split

How full are the leaves after N inserts? With 50/50 splits, the answer depends on the order:
`bench/fill_factor` inserts 10^5 and 10^6 keys (4 KiB pages, 254 entries per leaf) in four
orders and measures the leaves ([docs/data/fill-factor.csv](data/fill-factor.csv)).

![average leaf fill after 10^6 inserts, by order and split policy](img/bench/fill-factor.png)

| Order (10^6 keys) | `Half` | `RightmostAppend` |
|---|---|---|
| ascending | 50.4% (7,812 leaves, 32.3 B/key) | **90.2%** (4,367 leaves, 18.0 B/key) |
| descending | 50.0% | 50.0% |
| random | 69.7% | 69.7% |
| clustered (runs of 1 to 100) | 65.4% | 65.4% |

- **Random** lands near ln 2 ≈ 69%, the classic result for random B-tree inserts (Yao, 1978):
  a leaf is somewhere between just split (50%) and about to split (100%), and the distribution
  settles at about 69%. The 10^5 run reads 74.9%; it is a smaller tree, still in a transient
  state.
- **Ascending** is the worst case for a 50/50 split: every insert goes to the rightmost leaf,
  which splits in half, and the left half is never touched again. Every leaf but the last stays
  at 50%, so the tree is twice the size it needs to be. Ascending keys are common
  (auto-increment ids, timestamps), so this is the case worth fixing.
- **Descending** is the mirror image, and an uneven split of the leftmost leaf would fix it the
  same way. It is less common in practice and not done.
- **Clustered** runs arrive in a random order, so almost every run lands between existing keys and
  splits happen in the middle of the tree. That is close to random inserts, and so is the fill.

**The fix: `SplitPolicy::RightmostAppend`.** When the full leaf is the rightmost leaf (no
`next_leaf`) and the new key goes at its very end, split 90/10 instead of 50/50: the left leaf
keeps 90% and stays nearly full forever, and the new right leaf has room for the next run of
appends. Any other split stays 50/50. This is the same idea as SQLite's "quickbalance" and
PostgreSQL's fillfactor for rightmost B-tree page splits. Ascending inserts go from 50% to 90%
fill (44% fewer leaves). Random, descending and clustered inserts are unchanged, because their
splits are almost never appends to the rightmost leaf.

The policy is stored in the meta page (byte 77, which was reserved), like the merge policy, so
a reopened tree keeps splitting the same way. Two things change with it:

- `validate()` allows the rightmost leaf to be below the minimum fill (it needs at least one
  entry) under `RightmostAppend`, because the 10% right half is under the minimum by design.
- Redistribution must not undo it. Running the differential tests with the new policy found a
  real bug: an underfull rightmost leaf borrowed from a left sibling that had only the minimum
  plus one, and evening out left **both** below the minimum. The rule is now "a sibling can lend
  only if it is above the minimum **and** the two together have at least two minimums"
  (`can_lend` in `btree.hpp`). Under `Half` the second condition always holds, so its
  behaviour is unchanged.

`Half` stays the default: it is the textbook behaviour, every earlier experiment used it, and
the gain only appears for append-heavy workloads. `create(store, merge, SplitPolicy::RightmostAppend)`
opts in; the property tests run both.

## Benchmarks

The numbers, the plots, the machine and the exact commands are in
[bench/README.md](../bench/README.md), with a summary in the [README](../README.md#benchmarks).
