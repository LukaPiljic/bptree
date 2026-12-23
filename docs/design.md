# Design overview

A B+ tree index in C++20 whose nodes are fixed-size pages. Today the pages live in memory. The
design is meant to let them move to disk, behind a buffer pool and a write-ahead log, without
rewriting the tree.

This page is the map. The details are in [pages and nodes](01-pages-and-nodes.md),
[splits and merges](02-splits-and-merges.md) and [iterators](03-iterators.md).

## Goals

- A correct B+ tree: insert, lookup, delete with merge and redistribution, ordered iteration, range
  scans.
- Nodes stored as fixed-size pages, addressed by `PageId`, never by pointer.
- Every structural change checked by an invariant checker and by randomized tests.
- No performance claim without a benchmark that can be reproduced.
- A write-up for each concept, next to the code that implements it.

**Not goals:** SQL or a query engine, multi-version concurrency, replication, or being a drop-in
`std::map` with allocators and every member function.

## The page store seam

The whole design hangs on one interface: the tree only ever asks a *page store* for pages by id.

```
  BTree<Key, Value, ...>     insert / erase / find / range / scan / validate
        |
        |   fix(id, mode)  allocate()  free(id)      the PageStoreFor concept
        |
  page store                 today:   InMemoryPageStore
                             planned: a buffer pool over a page file, plus a log
```

`fix` returns a `PageGuard`, an RAII handle that keeps the page in place while it is held and
unfixes it exactly once. Everything above the seam is written once; what is below it can be
replaced.

Two other approaches were rejected ([ADR 0001](adr/0001-page-native-tree.md)):

| Approach | Trade-off |
|---|---|
| **Page-native tree, in-memory store first** (chosen) | Harder start: byte layouts, alignment, fixed-size keys. The tree code can stay when the pages move to disk. |
| Pointer-based tree, rewritten for disk later | The easiest place to learn splits, but the node layer is written twice. |
| Memory-map the file and let the OS page it | Gives up control over eviction and write order, which a storage engine needs ([Crotty, Leis and Pavlo, 2022](#further-reading)). |

## Repository layout

```
bptree/
├── include/bptree/
│   ├── common/        PageId, Lsn, assertions, configuration
│   ├── page/          Page, PageGuard, the page store concept, InMemoryPageStore
│   └── btree/         BTree, node layouts, iterators, policies, stats, trace events
├── tests/             unit and differential tests
├── bench/             benchmarks, results and the plot script
├── tools/             REPL, Graphviz output, experiments, WebAssembly bindings
├── web/               the browser visualizer (React and TypeScript)
└── docs/              these pages, decision records, pictures and data
```

## Main decisions

| Decision | Why |
|---|---|
| 4 KiB pages by default, page size a template parameter | Matches common disk and OS pages; 128-byte pages give deep trees in tests |
| 64-bit `PageId`: 16-bit segment, 48-bit page number | Several trees can share one store |
| Keys and values in separate arrays inside a leaf | Binary search touches only keys, 8 per cache line instead of 4 pairs |
| Unique, fixed-size keys and values | Capacity is known at compile time and no node needs an offset table |
| No parent pointers, a stack of page ids instead | A split does not rewrite the children it moves ([ADR 0006](adr/0006-path-stack-and-reactive-splits.md)) |
| Splits only on overflow, 50/50 by default | Simple; an optional 90/10 split helps ascending keys ([fill factor](03-iterators.md#fill-factor-and-the-uneven-rightmost-split)) |
| Full merge and redistribution, with a policy switch | The textbook behaviour and the one many production systems use can be compared ([experiment](02-splits-and-merges.md#the-experiment)) |
| Iterators hold a page guard, and `*it` is a value | No reference can outlive its page ([ADR 0002](adr/0002-forward-iterator-pins-on-copy.md), [ADR 0003](adr/0003-dereference-returns-pair-by-value.md)) |

## Public API

```cpp
template <FixedSizeKey Key, FixedSizeValue Value,
          std::strict_weak_order<Key, Key> Compare = std::less<Key>,
          std::size_t PageSize = kDefaultPageSize,                       // 4096
          PageStoreFor<PageSize> Store = InMemoryPageStore<PageSize>,
          class Observer = NoopObserver>
class BTree;
```

A tree is made with `BTree::create(store)`, or picked up from a store that already holds one with
`BTree::open(store)`. The caller owns the store and keeps it alive.

| Operation | Returns | Note |
|---|---|---|
| `get(k)` | `std::optional<Value>` | the everyday lookup |
| `contains(k)` | `bool` | |
| `insert(k, v)` | `bool` | false if `k` exists, nothing changed |
| `insert_or_assign(k, v)` | `bool` | true if newly inserted |
| `erase(k)` | `bool` | false if absent |
| `begin()`, `end()`, `rbegin()`, `rend()` | iterator | bidirectional, in key order |
| `find(k)`, `lower_bound(k)`, `upper_bound(k)` | iterator | `end()` if there is no such entry |
| `range(lo, hi)` | view over `[lo, hi)` | for range-based `for` and `std::ranges` |
| `scan(lo, hi, f)` | | calls `f(keys, values)` once per leaf, faster for long scans |
| `size()`, `empty()`, `height()` | | kept in the meta page |
| `stats()` | `TreeStats` | nodes and fill per level, free pages, bytes per key |
| `validate()` | | asserts every invariant, in debug builds |

Any insert or erase invalidates all iterators, and iterators must be destroyed before the tree is
modified ([rules](03-iterators.md#invalidation-rules-and-the-debug-modification-counter)). The tree
is single-threaded. Broken invariants and misuse are assertions in debug builds.

## How it is checked

- **Invariant checker.** `validate()` checks key order, separator bounds, fill, levels, the leaf
  chain, and that every page is either in the tree or on the free list.
- **Differential tests** run seeded random workloads on the tree and on `std::map` side by side.
- **Sanitizers.** Out-of-bounds access is the classic bug of byte-level node code, so CI runs the
  whole suite under AddressSanitizer and UndefinedBehaviorSanitizer.
- **Two compilers.** GCC and Clang, warnings as errors, plus clang-tidy.

## Planned: pages on disk

None of this is implemented. It is written down because it explains choices that are already in the
code, such as the unused `page_lsn` and `checksum` fields in the page header.

**Buffer pool.** A fixed number of frames over a page file, where page *n* lives at offset
*n* × page size. `fix` pins a frame and reads the page on a miss, after evicting a page nobody has
pinned; `unfix` releases it. Clock is the intended eviction policy, with LRU for comparison. Only
pages that were really written should become dirty.

**Write-ahead log.** A split changes several pages, and after a crash either all of those changes
must survive or none. The plan is a single-writer version of ARIES:

1. A page may go to disk only after the log up to its `page_lsn` is on disk.
2. A commit returns only after its log record is on disk.
3. Recovery finds the unfinished transactions, repeats the logged changes that are missing from the
   pages, then rolls the unfinished ones back.

## Further reading

1. Alex Petrov, *Database Internals* (O'Reilly, 2019). Chapters 2 to 6 cover B-trees and file formats.
2. Goetz Graefe, *Modern B-Tree Techniques* (Foundations and Trends in Databases, 2011).
3. Viktor Leis et al., *The ART of Practical Synchronization* (DaMoN 2016).
4. Marcus Müller, Lawrence Benson, Viktor Leis, *B-Trees Are Back: Engineering Fast and Pageable Node Layouts*.
5. Viktor Leis et al., *LeanStore: In-Memory Data Management Beyond Main Memory* (ICDE 2018).
6. Viktor Leis et al., *Virtual-Memory Assisted Buffer Management* (SIGMOD 2023).
7. Andrew Crotty, Viktor Leis, Andrew Pavlo, *Are You Sure You Want to Use MMAP in Your Database Management System?* (CIDR 2022).
8. C. Mohan et al., *ARIES: A Transaction Recovery Method* (ACM TODS, 1992).
9. CMU 15-445, *Database Systems*, lectures on buffer pools, B+ trees, logging and recovery.
