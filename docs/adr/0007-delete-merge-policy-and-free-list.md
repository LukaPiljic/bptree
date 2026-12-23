# ADR 0007: Delete with even-out redistribution, a stored merge policy, and a tree-level free list

- Status: Accepted
- Date: 2026-12-16
- Source: `include/bptree/btree/btree.hpp`, `node.hpp`, `meta.hpp`,
  `merge_policy.hpp`, see also [02-splits-and-merges.md](../02-splits-and-merges.md)

## Context

Insert can only grow the tree. Erase has to keep the invariants `validate()` checks: sorted keys,
separator bounds, all leaves at the same depth, a correct leaf chain, and under the textbook
rules every non-root node at least half full. Pages that a merge makes redundant must go
somewhere they can be reused, and on disk that place has to survive a restart without extra
metadata. The other question is merge-at-half against merge-only-when-empty, the policy PostgreSQL's nbtree and the Johnson and Shasha paper argue for.

The constraints from ADR 0006 still hold: no parent pointers (the path stack, now with child
slots, is the way back up), few pages fixed at once, and every changed page is a log record on disk.

## Decision

1. **Siblings from the same parent only, left first.** On underflow, try to redistribute with the
   left sibling, then with the right one, then merge (into the left page, or the right page into
   the leftmost child). The separator between two siblings is in the parent we already hold.
2. **Redistribute by evening out**, through an overflow buffer that holds both pages' entries
   (for inner nodes, with the parent's separator in the middle): the mirror of the split. The
   leaf separator becomes the right page's first key; the inner separator rotates through the
   parent.
3. **Merge into the left page.** A leaf merge drops the separator, an inner merge pulls it down.
   The left page keeps its `PageId` and its place in the leaf chain; the right page is freed.
4. **Rebalance upward in a loop** over the path stack, and **collapse the root** when an inner
   root has no keys and one child. The tree shrinks only at the root.
5. **`kMinFill = kCapacity / 2`, rounded down**, so that a merge always fits.
6. **A free list owned by the tree**: freed pages are formatted as `FreeNode` (type `Free`, a
   `next_free` link) and threaded into a LIFO list whose head is in the meta page. Splits and new
   roots pop it before asking the store for a new page. `validate()` accounts for every page:
   meta + tree + free = allocated in the store.
7. **`MergePolicy { Eager, OnlyWhenEmpty }`, chosen at `create` and stored in the meta page**
   (format version 2). `OnlyWhenEmpty` removes only empty leaves and empty inner nodes, and
   `validate()` checks the minimums of the stored policy.

## Alternatives

| Alternative | How it works | Why not (now) |
|---|---|---|
| Borrow exactly one entry | Move a single entry from the richer sibling. | Simpler, but leaves the node at exactly the minimum, so the next erase underflows it again. Evening out reuses the split's buffer code and moves as much as the sibling can spare. |
| Siblings across parents (cousins) | Rebalance with the neighbour in the leaf chain even if it has another parent. | The separator between them is in an ancestor we may not hold; it needs more pages fixed and more cases. |
| `store.free()` instead of a tree free list | Hand freed pages back to the page store. | On disk the store would need to persist its own free list, and the tree could no longer prove that it leaks no page. The tree's list is in its own pages and survives a restart for free. |
| Policy as a template parameter | `BTree<..., MergePolicy P>`, decided at compile time. | No run-time branch, but two types everywhere, and a tree opened from disk could not be checked against the policy it was built with. One branch per underflow costs nothing measurable. |
| Never merge at all | Let pages empty and stay. | The comparison point in the experiment: the tree never shrinks, and scans read empty pages. `OnlyWhenEmpty` is the cheapest variant that still gives pages back. |
| Tombstones and background cleanup | Mark entries deleted, remove them later, like PostgreSQL's VACUUM. | Pays off with concurrency and MVCC; not worth it in a single-threaded tree. |

## Consequences

- One erase changes up to five pages per merge (the two siblings, the parent, the next leaf for
  the chain, the meta page for the free list and size), plus two more pages per level (the
  inner sibling and the next parent) when the merge propagates. A write-ahead log must
  log them as one atomic group.
- The meta page is written on every erase (size) and every structural change (free list head,
  root, height), so on disk it would always be dirty, as it already was for insert.
- Under `Eager` the thresholds for merge and split are both at half a page, so a pattern of two
  inserts and two erases at the boundary can split and merge the same pages over and over. It
  costs pages, not correctness; `OnlyWhenEmpty` has a much wider gap.
- `validate()` depends on the policy stored in the meta page, and trees of format version 1
  are rejected by `open` in debug builds (its checks are assertions).
- The experiment ([data](../data/README.md#merge-policy-spacecsv)) shows the trade-off: after a random 90%
  erase `OnlyWhenEmpty` keeps every page at 7% fill and a 10k-key scan reads 8x the leaves; under
  range erase both policies are identical; in the steady state `OnlyWhenEmpty` costs 1.4% more
  leaves. `Eager` stays the default. The benchmarks do not time `OnlyWhenEmpty`, so whether the
  steady-state numbers justify changing it is still open.
