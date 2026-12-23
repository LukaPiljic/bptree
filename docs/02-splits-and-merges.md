# Splits and merges

How the [pages and node layouts](01-pages-and-nodes.md) become a working B+ tree: a metadata page,
lookup, and insert with leaf, inner and root splits, checked by an invariant walker and by
randomized tests against `std::map`. Then the other direction: erase with redistribution, merge and root collapse, a
free list for the pages merges give back, and two merge policies with an experiment on what they
cost in space. The insert half comes first, the delete half second, and they mirror each other.
Every picture below was drawn by `tools/btree_dot` from a real tree (commands in
[img/README.md](img/README.md)).

Code: `include/bptree/btree/btree.hpp` (tree), `meta.hpp` (metadata page), `merge_policy.hpp`,
`dot.hpp` (Graphviz).
Decision records: [ADR 0006](adr/0006-path-stack-and-reactive-splits.md) (insert),
[ADR 0007](adr/0007-delete-merge-policy-and-free-list.md) (delete).

## The metadata page

Page 0 of the tree's segment is the one fixed address. The root moves on every root split, so
the tree can't say "the root is page 1"; it says "the root is whatever page 0 says". The tree
object keeps only the store pointer, the comparator and the meta page's id; root, height and size
are read from the meta page every time, so the pages are the single source of truth and
`BTree::open` can pick up a tree from its pages alone.

| Offset | Size | Field | Why |
|---|---|---|---|
| 0 | 32 | `header` (`PageHeader`, type `Meta`) | same header as every page, so an LSN and a checksum work here too |
| 32 | 4 | `magic` (`"BPTR"`) | "this is not a B+ tree file" fails loudly on `open` (debug builds, see below) |
| 36 | 4 | `format_version` | "this is an older format" fails loudly too |
| 40 | 4 | `page_size` | a 4 KiB file opened as a 128-byte tree must not be misread |
| 44 | 2 | `key_size` | same for `sizeof(Key)` ... |
| 46 | 2 | `value_size` | ... and `sizeof(Value)` |
| 48 | 8 | `root` (`PageId`) | moves on every root split; this field does not |
| 56 | 8 | `free_list_head` | first page of the free list, invalid when it is empty |
| 64 | 8 | `size` | number of keys |
| 72 | 4 | `height` | 1 = the root is a leaf; the root's level is always `height - 1` |
| 76 | 1 | `merge_policy` | `Eager` or `OnlyWhenEmpty`, chosen at `create` |
| 77 | 1 | `split_policy` | `Half` or `RightmostAppend`, chosen at `create` (0 is `Half`, which is why adding it needed no new version) |
| 78 | 2 | `reserved` | explicit tail padding, zero |

80 bytes, no hidden padding (`static_assert` on the size and every offset), so it fits the smallest
128-byte test page. `format_version` is 2 since the merge policy was added; `open` rejects version 1. The checks in `open` are `BPTREE_ASSERT`s, so they run in debug
builds only: a release build opens a mismatched page without a word. Real errors for a bad file
belong to a disk-backed store. The price of keeping `size` here: every insert writes the meta page,
so on disk it would always be dirty.

## Lookup

`find_leaf` starts at the root from the meta page. In an inner node, `upper_bound` over the
separators picks the child (a key equal to a separator goes **right**, because the separator is a
copy of the first key of the right leaf); in the leaf, `lower_bound` finds the key or proves it
is absent. Each child is fixed before the parent's guard is released, and each child's level must
be exactly one below its parent's (asserted: a wrong level is the first sign of a broken split).
`get` returns `std::optional<Value>` **by value**: a reference into the page would dangle the
moment the guard unfixes.

Cost: one page per level and about log₂(capacity) comparisons per page. On 4 KiB pages with 8-byte
keys and values, a leaf holds 254 entries and an inner node 253 keys (254 children), so about 8
comparisons per page. Three levels hold up to 254 × 254 × 254 ≈ 16 million keys when nodes are
full; at the ~69% fill that random inserts give, 10 million keys need a fourth level. Either way
a lookup costs 3 to 4 page fixes and about 30 comparisons.

## Path stack versus parent pointers

The page header has no parent field. When an inner node splits, half of its children (126 of 254
on 4 KiB pages) get a new parent; with parent pointers every one of them would have to be fixed
and rewritten, and on disk each of those is a dirty page and a log record. Instead `find_leaf` pushes
the `PageId` of every inner node it passes onto a small stack (`std::array<PageId, 32>` and a
depth), and after a split insert pops its way back up. (Each entry also
holds the child slot, see [Erase](#erase); the separator goes in at that recorded slot.)

The stack holds **ids, not guards**. Walking down, at most two pages are fixed (parent and child).
On the way back up, a parent is fixed again by its id only after the pages below it were let go.
No page is ever fixed twice at the same time, which would deadlock on a write latch, and the
number of fixed pages stays small enough for a buffer pool with a handful of frames.

## Copy up: the leaf split

When the leaf is full, `split_leaf` copies its 6 entries plus the new one, in order, into a local
overflow buffer of 7, writes the first 4 back into the left leaf and the last 3 into a newly
allocated right leaf, and links the new leaf into the chain (four links on three pages: the
right leaf's `next` and `prev`, the old right neighbour's `prev`, the left leaf's `next`). The
separator is the right leaf's first key, and it is **copied** up: it stays in the leaf, because
leaves hold all the data. It satisfies `left keys < separator <= right keys`, which is exactly the
rule `upper_bound` relies on in lookup.

Before: 6 keys fill the root leaf (128-byte pages, capacity 6).

![root leaf with 6 keys](img/leaf-split-before.svg)

After inserting 70: the leaf split 4 + 3 (`10 20 30 40` | `50 60 70`), and **50 was copied up**:
it is the separator in the new root and still the first key of the right leaf. The split leaf
was the root, so a new inner root was created above it (height 2).

![after the first leaf split](img/leaf-split-after.svg)

In the parent, the new separator goes in at `child_slot(parent, separator)`. Keys shift right from
that slot, children from `slot + 1`: the old left child keeps its place and the new right child
goes immediately right of the new separator.

## Move up: the inner split

When the parent has no room, it splits too. `split_inner` builds an overflow buffer of 6 keys and
7 children, keeps keys `[0, 3)` and children `[0, 3]` in the left node, and creates a right node
at the same level with keys `(3, 5]` and children `[4, 6]`. Key 3 **moves** up: it goes to the
grandparent and is in neither half, because inner keys only route. Keeping it in the right half
as well would be a second route for the same keys, which `validate()` flags.

Before: the root has 5 separators and 6 children, and the rightmost leaf is full.

![root inner node full](img/inner-split-before.svg)

After inserting 270: the leaf `210 ... 260` split and **250 was copied up** into the root, which
overflowed with `50 90 130 170 210 250`. The root split 3 / 1 / 2: `50 90 130` stay left, **170
moved up** into a new root, and `210 250` went right. Height 3.

![after the first inner split](img/inner-split-after.svg)

The pending `(separator, right node)` pair travels up the path stack until a parent has room or
the stack is empty.

## The root split: the only way up

If the node that split was the root, `grow_root` allocates a new inner root one level above the
old one, with one separator and the two halves as children, and writes the new root and
`height + 1` into the meta page. Growing at the top adds one level to every root-to-leaf path at
once, so all leaves always stay at the same depth. `validate()` checks that through the level
field: every child is exactly one level below its parent, and leaves are level 0.

## Reactive versus eager splits

The tree splits reactively: a node splits only when an insert actually overflows it, and then the split
propagates upward through the path stack. The alternative splits every full node on the way
**down**, so a parent always has room when its child splits and no way back up is needed. It
splits nodes that would never have overflowed, but it lets a thread release the latches on the
ancestors early, which is why it goes together with latch crabbing. The
other classic answer under concurrency is the B-link tree (Lehman and Yao; PostgreSQL's nbtree).
Both are compared in
[ADR 0006](adr/0006-path-stack-and-reactive-splits.md).

## Testing

**Invariants.** `validate()` walks the whole tree and asserts, with the page number in the
message:

1. Keys in each node are strictly increasing under the comparator.
2. Every key in a subtree lies in its separator bounds `[lo, hi)`: the same half-open rule as
   `upper_bound`, so the checker and the search agree by construction.
3. Every non-root node holds at least its minimum (3 entries per leaf and 2 keys per inner node on
   128-byte pages); an inner root needs at least 1 key.
4. Every child is exactly one level below its parent, so all leaves are at the same depth, and the
   root's level is `height - 1`.
5. The leaf chain runs left to right through all leaves, with `prev` and `next` matching and open
   at both ends.

It also checks that the leaf counts add up to `size()` and that no page is reached twice. The
split tests call it after every insert (the 100,000-key test every 1,000), so a split that breaks
the tree fails close to the insert that broke it; the property tests call it every N ops. It is
O(n), and under `NDEBUG` it walks but checks nothing (the REPL and `btree_dot` are built with
`-UNDEBUG` so their `validate` checks in every preset).

**Differential tests against `std::map`.** `tests/property/differential_test.cpp` runs a seeded
random op mix (the current mix is in [Testing the delete half](#testing-the-delete-half)) on the tree
and a `std::map` side by side, compares every return value, and every N ops runs `validate()`, compares
`size()`, and walks the whole leaf chain against the map element by element.

- Configurations: `<u64, u64>` on 128-, 256- and 4096-byte pages, and `<std::array<char, 16>, u64>`
  on 256-byte pages.
- Key distributions: uniform over a large range, uniform over `[0, 500)` (mostly duplicates),
  ascending, descending, and clustered runs.
- 10 fixed seeds in the suite. `BPTREE_SEED`, `BPTREE_OPS` and `BPTREE_CHECK_EVERY` override them
  for long local runs, and the seed is printed **before** a run starts, because a failing
  `BPTREE_ASSERT` aborts the process before GoogleTest could print it.

**Why 128-byte pages.** A 4 KiB tree needs tens of thousands of keys to reach height 3; a 128-byte
tree reaches height 3 at 27 keys. With 2,000 ops of a mix without erase, the 128-byte trees
reached height 5 or 6 and the 256-byte trees height 4, so inner splits at every level happen thousands of
times per run. The 4 KiB configuration (20,000 ops) stays at height 2; it is there to test the real
page size, not depth.

**One long run** (measured before erase and scans joined the mix: 50% `insert`, 20%
`insert_or_assign`, 20% `get`, 10% `contains`; today's suite gives other heights and key counts). One million ops per configuration and distribution, under ASan + UBSan, full
check every 10,000 ops, one random seed (3922115898), GCC 13 Debug, the four configurations in
parallel. All 20 runs passed. About 700,000 keys at the end, except 505,000 for clustered and 500
for the small range:

| Configuration | Height: uniform / ascending / descending / clustered / small range | Wall time (5 runs) |
|---|---|---|
| `u64, u64`, 128 B | 9 / 10 / 12 / 9 / 4 | 364 s |
| `u64, u64`, 256 B | 6 / 7 / 7 / 6 / 3 | 218 s |
| `char[16], u64`, 256 B | 7 / 8 / 8 / 7 / 3 | 454 s |
| `u64, u64`, 4 KiB | 3 / 3 / 3 / 3 / 2 | 113 s |

Run the same five tests of one line, with today's op mix, with
`BPTREE_SEED=3922115898 BPTREE_OPS=1000000 ./build/asan/tests/property/bptree_property_tests --gtest_filter='Differential/u64_u64_128_eager.Uniform*:Differential/u64_u64_128_eager.Ascending:Differential/u64_u64_128_eager.Descending:Differential/u64_u64_128_eager.Clustered'`.

What differential testing does not prove: it only finds bugs on paths the random ops reach, and
`std::map` can't tell us anything about page-level properties (pins, fill, layout). Those are
what `validate()` and the unit tests cover.

## Fill factor

Ascending and descending inserts always split the same edge leaf, and the half they leave behind
is never touched again. Because the left half keeps the extra entry, ascending runs leave leaves
4/6 full and descending runs 3/6 on 128-byte pages, which is why descending runs reach height 6
where ascending ones reach 5. On 4 KiB pages both are about 50%. Random inserts average about 69%
(ln 2). The fix, an uneven split for the rightmost leaf, and the measurement are in
[Iterators and range scans](03-iterators.md#fill-factor-and-the-uneven-rightmost-split).

## Erase

`erase(key)` walks down like lookup, but the path stack now stores the **child slot** next to each
inner node's id, so the way back up knows which child of the parent it came from without
searching again. The leaf is first fixed in `Read` mode; on a miss nothing was dirtied and erase
returns `false`. On a hit the leaf is fixed again in `Write` mode, the keys and values after the
slot shift one place left, and `size` in the meta page goes down by one.

The separators above are left alone, even when the erased key was the leaf's first key and is
also a separator. A separator only has to **route**: `left keys < separator <= right keys` still
holds after the key is gone, so `upper_bound` still picks the right child. Such stale separators
show up in the pictures below (170 and 330 in the inner merge) and `validate()` accepts them,
because its bounds check is the same half-open rule.

## Underflow and the minimum

A non-root node must hold at least `kMinFill = kCapacity / 2` (rounded down). An erase that leaves
a node below that is an **underflow**, and the node is fixed with one of its siblings. On 128-byte
pages:

| Node | Capacity | Minimum (non-root) | Underflow at | A sibling can lend at | Merge result |
|---|---|---|---|---|---|
| Leaf, 8-byte key and value | 6 entries | 3 | 2 entries | 4 or more | 2 + 3 = 5 entries, fits in 6 |
| Inner, 8-byte key | 5 keys / 6 children | 2 | 1 key | 3 or more | 1 + 1 (separator) + 2 = 4 keys, fits in 5 |

**Why a merge always fits.** The underflowing node has `kMinFill - 1` entries and a sibling that
can't lend has exactly `kMinFill`, so a leaf merge holds `2 * kMinFill - 1` and an inner merge
`2 * kMinFill` keys (the separator it pulls down is the +1). With `kMinFill = floor(kCapacity / 2)`
both are at most `kCapacity`. Rounding up would break this for odd capacities: an inner node with
5 keys would need a minimum of 3, and 2 + 1 + 3 = 6 keys don't fit. The comment next to `kMinFill`
in `node.hpp` says the same.

The root is exempt: a root leaf may go down to 0 entries, and an inner root needs 1 key (2
children). Under `OnlyWhenEmpty` (below) the minimums are 1 entry per leaf and 0 keys per inner
node instead, and `validate()` reads the policy from the meta page to know which set to check.

## Redistribution versus merge

`rebalance` looks at the siblings that share the underflowing node's **parent** (never a cousin:
the separator between them must be in a page we already hold), **left first**:

1. If the left sibling has more than the minimum, redistribute with it.
2. Otherwise, if the right sibling has more than the minimum, redistribute with it.
3. Otherwise both are at exactly the minimum: merge with the left sibling, or with the right one
   for the leftmost child.

Redistribution comes first because it **never propagates**: both pages stay, the parent keeps its
number of children and only one separator changes. A merge removes a child from the parent, which
can underflow the parent in turn.

Redistribution **evens out** the two pages instead of borrowing a single entry. It copies both
pages into an overflow buffer, the mirror of the split, and writes back half and half. Borrowing
one entry leaves the node at exactly the minimum, so the next erase underflows it again;
evening out moves as many entries as it can spare, and the same code handles every case.

![two leaves, 4 and 3 entries](img/leaf-redistribute-before.svg)

**Leaf redistribution.** Erasing 70 leaves the right leaf with 2 entries; its left sibling has 4
and lends: the six entries are split 3 + 3, and the new separator is the right leaf's new first
key, **40, copied up** exactly as in a leaf split.

![after erasing 70: 3 + 3, separator 40](img/leaf-redistribute-after.svg)

**Inner redistribution** works the same way with one difference: the separator is part of the
buffer. The buffer holds the left node's keys, then the parent's separator, then the right node's
keys (and all children of both), so the separator **rotates**: it comes down into one node, and
the key at the split point goes up to the parent in its place. This is move up from the inner
split, run on two nodes at once.

## Leaf merge versus inner merge

These two pictures are the mirror of copy up versus move up.

![three leaves at the minimum](img/leaf-merge-before.svg)

**Leaf merge: the separator is dropped.** Erasing 70 leaves the middle leaf with 2 entries, and
neither sibling can lend (both have 3). The middle leaf moves into its left sibling (3 + 2 = 5
entries) and the separator **50 disappears** from the parent: it only routed between two pages
that are now one, and its key, if it still exists, is in the leaf, where all data lives. The right
page is unlinked from the leaf chain (left -> right -> next becomes left -> next, three pages, two
links) and goes onto the free list.

![after erasing 70: merged into the left leaf](img/leaf-merge-after.svg)

![height 3, the two right inner nodes at the minimum](img/inner-merge-before.svg)

**Inner merge: the separator is pulled down.** Erasing 380 merges two leaves under the right
inner node, which drops to 1 key. Its left sibling has only 2, so they merge, and the root's
separator **330 moves down** between them: `260 290` + `330` + `410`. Inner keys only route, so
when two inner nodes become one, the key that told them apart must route between their children
now. This is the exact reverse of the inner split, where the middle key moved up.

![after erasing 380: 330 pulled down](img/inner-merge-after.svg)

After a merge the parent has one child fewer. `rebalance_upward` loops up the path stack like the
split loop in insert: if the parent is still at or above its minimum it stops, if not it
rebalances the parent with its own siblings, one level higher each time.

## Root collapse: the only way down

![height 2, both leaves at the minimum](img/root-collapse-before.svg)

When a merge leaves an **inner root with no keys and one child**, every lookup would read a page
that routes everything to the same place. `collapse_root` makes that child the new root, writes
it and `height - 1` into the meta page, and frees the old root. Erasing 20 here merges the two
leaves, the root loses its last key, and the merged leaf becomes the root (height 1).

![after erasing 20: the merged leaf is the root](img/root-collapse-after.svg)

Like the root split, this changes the length of every root-to-leaf path at once, so all leaves
stay at the same depth. Insert grows the tree only at the root, erase shrinks it only at the
root. Under `OnlyWhenEmpty` the collapse can cascade: an inner root whose only child is an inner
node with 0 keys collapses again, until the root has at least one key or is a leaf.

**Can the height thrash?** After a root split the root has one key and two children, 4 + 3 on
128-byte pages. The collapse needs those two to merge, so one must drop below 3 while the other is at 3: two
erases (10, then 20, as in the pictures, take the left leaf from 4 to 2), leaving one root leaf of 5.
That leaf splits again on the second insert. So yes: under `Eager`, an adversarial pattern of
two inserts and two erases at the boundary changes the height every other operation, and the
gap does not grow with the page size, because both thresholds sit at half a page (128 + 127
entries after a 4 KiB split, a merge at 126 + 127). Each step costs a constant number of pages,
so it is slow, not wrong, and random workloads never hit it. The same thin gap exists between
**every** merge and split under `Eager`, not only at the root, and it is one of the arguments for
`OnlyWhenEmpty`, where a page must lose all its entries first.

## The free list

A merge or collapse gives a page back. The tree keeps its own **free list**: each free page is
formatted as a `FreeNode` (`PageType::Free`, plus `next_free`) and the head is
`free_list_head` in the meta page. `free_node` pushes a page, `allocate_node` pops one before it
asks the store for a new page, so the list is LIFO: the most recently freed page, likely still
in cache, is the next one reused. A freed page is filled with `0xDB` first in debug builds,
and its type is `Free`, so a stale `PageId` that is read as a leaf or inner node fails the type
assert instead of returning garbage.

The list lives in the tree's own pages, not in the store, so on disk it would survive a restart with no
extra metadata, and the tree can account for every page it owns. `validate()` does exactly that:
it walks the tree and the free list, checks that no page is in both and that the list has no
cycle, and checks that **meta + tree pages + free pages = pages allocated in the store**. A merge
that forgets to free a page fails here, even though no lookup would ever notice.

## Two merge policies

`BTree::create(store, policy)` stores a `MergePolicy` in the meta page:

- **`Eager`** (the default, the textbook B+ tree): every underflow redistributes or merges, so
  every non-root node stays at least half full.
- **`OnlyWhenEmpty`**: erase never rebalances. A leaf is removed only when its last entry goes, an
  inner node only when its last child goes, and the root collapses as above. This is what
  PostgreSQL's nbtree does (it deletes only empty pages, during VACUUM), and what Johnson and
  Shasha argue for in *B-trees with inserts and deletes: why free-at-empty is better than
  merge-at-half* (1993): when inserts are at least as frequent as deletes, sparse pages refill
  and the restructuring merge-at-half does is mostly wasted.

The policy lives in the meta page rather than in a template parameter, so a reopened tree
is checked against the policy it was built with, and both policies are one type.

### The experiment

`tools/merge_policy_experiment` (data and command in [data/README.md](data/README.md)): 4 KiB
pages, 8-byte keys and values (254 per leaf), 1,000,000 random keys, then a workload on a fresh
tree each, then a refill back to 1,000,000. It counts pages, which are exact and the same on
every machine with libstdc++ (the keys are shuffled by `std::ranges::shuffle`). It does not
time the policies; no benchmark does yet.

**What theory predicts.** Under `OnlyWhenEmpty`, a leaf with ~177 entries (69% of 254) only
empties if every one of its keys is among the 90% erased: probability about 0.9^177, roughly
10^-8. So after a random 90% erase almost no page is freed, and leaves are left about 7% full.
Range erase empties whole leaves, so both policies should free the same pages. In the steady
state, sparse leaves refill, so the difference should be small.

| Workload, after the workload phase | Policy | Keys | Leaves | Free pages | Leaf fill | Leaves per 10k-key scan |
|---|---|---|---|---|---|---|
| (after load, both) | | 1,000,000 | 5,650 | 0 | 69.7% | 57 |
| random erase 90% | `Eager` | 100,000 | 677 | 5,001 | 58.2% | 68 |
| random erase 90% | `OnlyWhenEmpty` | 100,000 | 5,650 | 0 | 7.0% | **548** |
| range erase 90% (smallest keys) | `Eager` | 100,000 | 592 | 5,087 | 66.5% | 61 |
| range erase 90% (smallest keys) | `OnlyWhenEmpty` | 100,000 | 592 | 5,087 | 66.5% | 61 |
| steady, 1M ops 50/50 | `Eager` | 998,486 | 5,925 | 1 | 66.4% | 62 |
| steady, 1M ops 50/50 | `OnlyWhenEmpty` | 998,486 | 6,007 | 0 | 65.4% | 64 |

After the refill to 1,000,000 keys, the random-erase trees have 5,627 leaves (`Eager`, 70.0%) and
5,894 (`OnlyWhenEmpty`, 66.8%): the sparse leaves did refill, but unevenly, so some of them split
before others filled.

**What it means.** The predictions held. Which policy wins depends on what deletes look like:

- **Random deletes of most of the data** are the worst case for `OnlyWhenEmpty`: not a single page
  came back, and a range scan reads 8x as many leaves as under `Eager`. A table that shrinks by
  90% and stays small wants merging (or a rebuild, which is what PostgreSQL's `REINDEX` is for).
- **Range deletes** (dropping the oldest timestamps, the common case for time-ordered keys) empty
  whole leaves, and the two policies are identical, page for page.
- **The steady state**, the common case for a live table, costs `OnlyWhenEmpty` 1.4% more leaves
  and 2 more leaves per 10k-key scan, while it skips every redistribution and merge. That is
  Johnson and Shasha's result in this tree, and the reason production systems don't merge at
  half.

## Testing the delete half

**`validate()`** gained three things: the minimums depend on the stored policy (leaf 3 / inner 2
under `Eager` on 128-byte pages, 1 / 0 under `OnlyWhenEmpty`), page accounting against the store
with the free list included, and a cycle check on the free list. Every unit test calls it after
every erase.

**Unit tests** build exact trees page by page (`tests/unit/tree_builder.hpp`) and check each case
by its pages: leaf redistribution with the left and with the right sibling, leaf merge into the
left and, for the leftmost leaf, from the right, the leaf chain in both directions, root collapse
at height 2 and 3, inner redistribution and inner merge with the separator rotated or pulled down,
the free list (reuse, LIFO order, a cycle and a leak caught by `validate()`), both policies, and
whole-tree drains of 2,000 keys in three orders on 128-byte pages and 100,000 keys on 4 KiB pages.

**Differential tests** erase too. The op mix is 30% `insert`, 10% `insert_or_assign`, 22% `erase`,
15% `get`, 8% `contains`, 6% `range` or `scan` and 9% `lower_bound` / `upper_bound` / `find`. Half of the erase keys are taken from the map (the first key
at or after a random point), because with uniform keys from a large range almost every erase
would miss and the test would only exercise the trivial path. Random mixes alone keep the tree
near a steady size and rarely collapse the root, so seven workloads shrink it on purpose: drains
in ascending, descending and random order, four grow/shrink cycles (free list reuse), range
erase of the smallest 10% at a time, a steady state, and a key range of 500 where almost every op
underflows, redistributes or merges. After every drain a page census checks height 1, 0 keys,
and every page but the meta page and the root on the free list. `Eager` runs on all four
configurations above, `OnlyWhenEmpty` on the 128-byte and 4 KiB ones.

**One long run** (measured before scans joined the mix: 35% `insert`, 10% `insert_or_assign`,
25% `erase`, 20% `get`, 10% `contains`; the reproduce command below runs today's mix). One million ops per configuration, policy and test (`BPTREE_OPS=1000000`),
under ASan + UBSan, full check every 10,000 ops, one random seed (973765116), GCC 13 Debug, four
configurations in parallel. All 72 runs passed. In the five random mixes the trees end with
224,000 to 286,000 keys (306 for the small range), the steady state with 751,000; the workloads
grow to 500,000 keys first. Every drain, every grow/shrink cycle run and every range erase ended
at height 1 with all other pages on the free list.

| Configuration | Policy | Final height: uniform / small range / ascending / descending / clustered / steady | Wall time (12 tests) |
|---|---|---|---|
| `u64, u64`, 128 B | `Eager` | 9 / 4 / 9 / 10 / 9 / 9 | 2,446 s |
| `u64, u64`, 128 B | `OnlyWhenEmpty` | 9 / 5 / 9 / 11 / 9 / 10 | 2,475 s |
| `u64, u64`, 256 B | `Eager` | 6 / 3 / 6 / 6 / 6 / 6 | 1,207 s |
| `char[16], u64`, 256 B | `Eager` | 7 / 3 / 7 / 7 / 7 / 7 | 2,702 s |
| `u64, u64`, 4 KiB | `Eager` | 3 / 2 / 3 / 3 / 3 / 3 | 576 s |
| `u64, u64`, 4 KiB | `OnlyWhenEmpty` | 3 / 2 / 3 / 3 / 3 / 3 | 652 s |

`OnlyWhenEmpty` ends one level taller on the 128-byte pages where it matters (descending, small
range, steady): its sparse leaves need more pages for the same keys. Reproduce one line with
`BPTREE_SEED=973765116 BPTREE_OPS=1000000 ./build/asan/tests/property/bptree_property_tests --gtest_filter='Differential/u64_u64_128_lazy.*'`.

## Open question: delete on disk and under concurrency

A leaf merge changes five pages: the two leaves, the parent, the next leaf (its `prev` link) and
the meta page (free list head and size), and two more pages per level when it propagates (the
inner sibling and the next parent). On disk all of them must be logged as **one atomic group**, or a crash
in the middle leaves a page that is in neither the tree nor the free list. ARIES/IM (Mohan and Levine, 1992)
logs such structural changes as nested top actions. With concurrency, an erase that may merge
needs write latches on a sibling and the parent, not just on its own path, which is why latch
crabbing is harder for delete than for insert, and one more reason PostgreSQL only deletes empty
pages.
