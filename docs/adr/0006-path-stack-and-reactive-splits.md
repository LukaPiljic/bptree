# ADR 0006: Path stack of PageIds and reactive 50/50 splits

- Status: Accepted
- Date: 2026-12-15
- Source: `include/bptree/btree/btree.hpp`, see also
  [02-splits-and-merges.md](../02-splits-and-merges.md)

## Context

Nodes refer to their children by `PageId` (ADR 0001); there are no pointers between pages, and
the page header has no parent field. Insert finds the leaf by walking down from the root, but
after a split it has to go back **up**: the new right node needs a separator in its parent, the
parent may split in turn, and so on up to the root.

The tree is single-threaded and in memory, but it should also work on a buffer pool with a few
frames, and later with latch crabbing. Whatever we pick has to keep only a few pages fixed at a
time and must not make every split rewrite many pages, because on disk every changed page is a log
record.

## Decision

1. **No parent pointers. A path stack instead.** `find_leaf(key, &path, mode)` pushes the
   `PageId` of every inner node it passes onto a fixed-size stack
   (`std::array<PageId, kMaxHeight>` plus a depth, `kMaxHeight = 32`, asserted). After a split,
   `insert_into_parent` pops the parent's id and fixes it again in `Mode::Write`. (Each
   entry also holds the child slot taken on the way down, and the separator goes in at
   that slot; see ADR 0007.)
2. **The stack holds ids, not guards.** Walking down, a child is fixed before the parent's guard
   is released, so at most two pages are fixed during the descent. A split fixes the leaf, its new
   right sibling and the old right neighbour (for `prev_leaf`), then lets them all go before the
   parent is fixed. No page is ever fixed twice at the same time.
3. **Reactive splits.** A node splits only when an insert overflows it. The pending
   `(separator, left, right)` triple then travels up the stack: a parent with room takes it and
   the loop stops; a full parent splits and produces a new pending triple; past the root,
   `grow_root` allocates a new root one level higher and bumps `height` in the meta page.
4. **50/50 splits through an overflow buffer.** `split_leaf` and `split_inner` copy all
   `kCapacity + 1` entries (the old ones plus the new one) in order into local arrays, then write
   the left half back and the right half into a freshly allocated page. Leaves keep
   `(kCapacity + 2) / 2` entries on the left and copy the right leaf's first key up; inner nodes
   keep `(kCapacity + 1) / 2` keys on the left and move the next key up. One code path, no case
   analysis on which half the new key lands in.

## Alternatives

| Alternative | How it works | Why not (now) |
|---|---|---|
| Parent pointers in the page header | Every node stores its parent's `PageId`; go up by following it. | An inner split moves half the children (126 of 254 on 4 KiB pages) to a new parent, and every one of those pages must be fixed and rewritten. On disk that is 126 extra dirty pages and log records for one split. |
| Eager (preemptive) splits | Split every full node on the way down, so a parent always has room when a child splits. | No way back up is needed at all, and it is what latch crabbing wants (a parent can be released early). But it splits nodes that would never have overflowed, and needs a "split one entry before full" rule. The candidate for a concurrent version. |
| B-link tree (Lehman and Yao, 1981) | Every node has a right-sibling link and a high key; a reader that lands on a node that has split moves right. | The basis of PostgreSQL's nbtree and the best answer under concurrency, but it changes the page layout (high key in inner nodes) and the search loop. Background reading only. |
| Split in place, no overflow buffer | Decide first whether the new key goes left or right of the split point, then move entries directly. | Saves one copy of a page, but four cases to get right per node type. Worth trying later, with the differential tests as a safety net. |

## Consequences

- Insert fixes at most a handful of pages at once: two during the descent, three during a leaf
  split, then one parent per level plus a new right node, then the meta page. That fits a buffer
  pool with very few frames.
- `kMaxHeight = 32` is a hard limit with an assert. A 128-byte tree would need about 10^15 keys to
  get there, so the limit is never reached in practice.
- Latch crabbing later needs either eager splitting or a restart rule (release everything and
  descend again in write mode when a split turns out to be needed). The path stack alone is not
  enough under concurrency.
- A write-ahead log must log one insert with splits as one atomic group of page changes: the leaf, its new
  sibling, the old right neighbour, every parent touched, a new root if any, and the meta page.
- Ascending inserts leave every leaf half full, because the 50/50 split always leaves the left
  half behind and never touches it again. The fix (an uneven split for the rightmost leaf) is
  measured in [03-iterators.md](../03-iterators.md#fill-factor-and-the-uneven-rightmost-split), not
  part of this decision.
