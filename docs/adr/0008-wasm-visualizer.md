# ADR 0008: Visualize the real tree compiled to WebAssembly, through a compile-time observer

- Status: Accepted
- Date: 2026-12-18
- Source: `include/bptree/btree/trace.hpp`, `tools/viz/`, `web/`, see also
  [04-visualizer.md](../04-visualizer.md)

## Context

Anyone should be able to insert and delete keys and watch the tree split,
merge, redistribute and change its root, in a browser, without installing anything. There are
many B+ tree visualizers online already; almost all of them animate a separate JavaScript
implementation. That has a trust problem: what such a page shows is a tree nobody tested, and
"is this your tree, or a drawing of what you think it does?" is the obvious
question. This project's tree is tested by `validate()`, unit tests and differential property
tests against `std::map`, with two merge policies and fixed page capacities; a second
implementation would have to copy all of that by hand and would drift.

## Decision

1. **Compile the real `BTree` to WebAssembly** with Emscripten (pinned, 7.0.5) and embind. The
   browser calls a thin `Session` (insert, erase, state) that returns JSON; it draws what comes
   back and decides nothing about the tree.
2. **A compile-time observer** reports every structural change: `BTree` gets a last template
   parameter `Observer = NoopObserver` (a policy, like `Compare`), stored with
   `[[no_unique_address]]`, and every emit site sits under `if constexpr`. Without an observer
   the tree's size and code are unchanged (static_assert; micro benchmarks before and after within
   noise). The same hook can count splits and page fixes in benchmarks.
3. **Snapshots by peeking at page bytes.** After every event, the session reads the pages
   straight from the in-memory store (`InMemoryPageStore::peek`, tools only), because the
   interesting frames are the ones where the tree is mid-split and not a valid B+ tree.
4. **Assertions stay on in the wasm build** (`-UNDEBUG`), and `validate()` runs after every
   operation: a broken tree aborts the module rather than being drawn; the page reports it with
   a reproducing link and replays the operations on a fresh instance.

## Alternatives

- **A JavaScript reimplementation.** Faster to start and smaller to download, but it shows a tree
  that is not the tested one, must be kept in sync by hand (merge policy, separator rules,
  capacities), and reads as one more teaching toy.
- **A virtual observer** (`Observer*` with virtual `on_event`). Simpler types, but an indirect
  call per page visit on the hot path even when nobody listens, and a pointer in every tree.
  The template costs nothing when off; its price is one more template parameter.
- **Server-side rendering** of Graphviz images (the `btree_dot` tool behind an HTTP endpoint).
  Real tree, but needs a server to host and pay for, has no step-by-step animation, and goes
  down when the server does. Static files on any host need none of that.

## Consequences

- The tree gains one template parameter and a dozen `if constexpr` emit sites, each right after
  the function that writes the pages. `EventsAccountForPages` ties the events to the page count.
- Emscripten is a pinned, manual dependency, outside the repo (`~/emsdk`). The wasm build and
  its Node tests (`cmake --workflow --preset wasm`) run in `pages.yml` on every push to `main`,
  before the site is deployed.
- Building for wasm32 found the store indexing its slot vector with 64-bit page numbers (a
  narrowing on 32-bit `size_t`); fixed with explicit casts after the bounds checks.
- Two tree instantiations (128 and 256 byte pages) go into the module: 117 KB of wasm and 40 KB
  of JavaScript glue, uncompressed (21 KB once Vite minifies it).
- Hosting: GitHub Pages, deployed by the workflow. The fallback is a single-file build
  (`-sSINGLE_FILE`) uploaded by hand to any static host.
