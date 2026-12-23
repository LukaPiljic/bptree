# ADR 0001: Page-native tree, in-memory page store first

- Status: Accepted
- Date: 2026-12-12
- Source: the "Approaches" section of [design.md](../design.md)

## Context

The project starts with a B+ tree that lives in memory. The step after that is a storage engine: a
page file, a buffer pool, and a write-ahead log with crash recovery.

The question is how the tree's nodes are represented in memory, so that the later work goes into
the buffer pool and the log instead of into rewriting the tree.

## Decision

Approach A: nodes are fixed-size byte pages (4 KiB by default) from day one. Nodes refer to each
other by `PageId`, never by pointer, and the tree only reaches pages through a page store interface
with fix / unfix.

Today the page store is a vector of pages in memory (`InMemoryPageStore`). A page file plus buffer
manager can go behind the same interface, and the tree code stays almost unchanged.

## Alternatives

| Approach | How it works | Why not |
|---|---|---|
| B. Pointer-based tree, rewritten for disk | std::map-like container with `unique_ptr` children, moved onto pages later. | Easiest place to learn splits, but the whole node layer would have to be written twice. |
| C. mmap the file and let the OS page it | Nodes live in a memory-mapped file; the kernel decides what is in RAM. | Skips exactly the buffer management this project is meant to teach, and the DB community argues against it (Crotty, Leis, Pavlo, CIDR 2022). |

## Consequences

- Harder start: byte layouts, alignment, object lifetime inside a page, and fixed-size keys and
  values (`FixedSizeKey`, `FixedSizeValue` concepts) from the start.
- The tree starts in memory and can become disk-based without a rewrite.
- Any page can be written to disk and read back at another address, because nothing inside a page
  is a raw pointer.
- Out-of-bounds access in byte-level node code is the classic bug of this design, so sanitizer
  builds (ASan + UBSan) are part of CI.

## How the build reflects this

- `include/bptree/common/config.hpp` defines `kDefaultPageSize = 4096`. The smoke test checks that
  it is a power of two and a multiple of the 64-byte cache line.
- `CMakeLists.txt` declares one interface library per layer, linked in one direction:
  `bptree::btree` → `bptree::page` → `bptree::common`.
- Trade-off: all three layer targets share the single `include/` root. The link direction is
  declared in CMake, but the build does not stop a lower layer from including a higher layer's
  header. Keeping that direction is a code review rule for now.
- The `asan` preset (ASan + UBSan) runs in CI on GCC 13 and Clang 18, next to the `debug` preset.
