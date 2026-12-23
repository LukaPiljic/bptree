# The visualizer: the real tree in the browser

A web page where you insert and delete keys and watch this project's B+ tree split, merge,
borrow and change its root, one step at a time. It runs the actual C++ tree, compiled to
WebAssembly with Emscripten. The page decides nothing about the tree: every frame it draws
comes from an event the tree reported and a snapshot of its pages at that moment.

**Try it: <https://lukapiljic.github.io/bptree/>**

Run it locally:

```sh
source ~/emsdk/emsdk_env.sh        # Emscripten 7.0.5, see "Building" below
web/build.sh                       # wasm build + tests, then the React site into web/dist/
web/serve.py                       # web/dist on port 8000, tells the browser not to reuse old files
# open http://localhost:8000
```

While working on the front end, `cd web && npm run dev` serves it with hot reload on
http://localhost:5173 (it needs `web/wasm/`, which `cmake --workflow --preset wasm` makes).

## What the page shows

- **Pages drawn to scale.** Every page of a tree is the same width, because every page has the
  same size. The dark band is the 32-byte page header at its true share of the page (a quarter of
  a 128-byte page, an eighth of a 256-byte one), with the page number, type and fill in it. A leaf
  has one cell per entry it can hold (6 on 128-byte pages, 14 on 256-byte pages), so empty cells
  show the fill. An inner page interleaves narrow child-pointer cells with its keys (5 or 13), as
  it routes; each edge leaves from its pointer cell, and the bytes at the end that hold no whole
  entry are hatched. Leaves are linked by dashed arrows (the leaf chain).
- **One operation, one story.** Insert or delete a key and the player steps through the descent,
  the change in the leaf, and every split, borrow, merge or root change on the way up, with one
  sentence per step. A final frame shows the tree after the operation.
- **Keys move.** Every key is its own element with a stable id (a leaf key and a separator are
  different elements), so between two steps the same key travels: into its leaf on insert, to
  the new half of a split, across to a sibling on a borrow, into the surviving page on a merge,
  and a copied-up separator rises out of the leaf key it copies. Erased keys and freed pages fade
  where they were; the new half of a split slides out of the page that split.
- **Colour per kind of change.** Each operation family (insert, erase, split, borrow, merge,
  root change) has one colour, shown in the key under "Things to watch". The page a step changes
  gets a ring in that colour, the second page involved a dashed one, and the key the step is
  about is filled in. The path down from the root is drawn in the text colour, and a page no
  parent points at yet (the new half of a split, before its parent takes the separator) has a
  dashed border.
- **Controls.** Above the tree: key, Insert, Delete, insert 1, 2, 5 or 10 random keys, page size
  128 or 256 bytes, merge policy `Eager` or `OnlyWhenEmpty` ("Only when empty"), Reset, and the
  theme. Under it: Back, Play/Pause and Forward through all operations so far (arrow keys and
  space work too), speed (Slow 3 s, Normal 1.5 s, Fast 0.7 s per step), and the sentence for the
  current step. Below that, six one-click stories under "Things to watch".
- **Themes.** Dark (soft green-black) and light (off-white); the first visit follows the system
  setting, the toggle is remembered (`localStorage`). Every colour, size and motion
  value is a token in `web/src/styles/tokens.css`.
- **Fonts.** Onest and JetBrains Mono are part of the build (`@fontsource-variable` packages), so
  the page loads nothing from other servers. Their licenses, and those of React and the
  Emscripten runtime, are in `web/public/third-party-notices.txt`, linked in the footer; update
  that file when a dependency is added or replaced.
- **Links.** The address bar holds the tree (up to 300 operations, see the limits below):
  `?ps=128&mp=eager&ops=i5.i9.d3` replays the operations on a fresh tree, so copying the address shares the tree.

Limits: keys 0 to 9999, at most 300 keys in the tree, links of at most 300 operations. Inputs
outside those are rejected by the page and again by the C++ side. Past 300 operations the page
keeps working but says that the link no longer reproduces the tree.

## Events

The tree reports these through its observer (`include/bptree/btree/trace.hpp`), each after the
step has written its pages. One exception: under "Only when empty", the event that takes an
empty page out of the tree (`MergeLeaves` or `MergeInner` without a key) and its `PageFree`
come before the parent drops its pointer to that page, so those frames still show the
pointer; it is gone once the parent has been updated.

| Event | When |
|---|---|
| `Descend` | one per page fixed on the way down to the leaf (insert and erase only) |
| `LeafInsert` | the leaf had room for the new key |
| `LeafUpdate` | `insert_or_assign` overwrote an existing value |
| `LeafErase` | a key left its leaf |
| `LeafSplit` | a full leaf split; the separator is **copied** up (it stays in the right leaf) |
| `InnerSplit` | a full inner page split; the middle key is **moved** up (it stays in neither half) |
| `NewRoot` | the root split and the tree grew a level |
| `BorrowFromLeft`, `BorrowFromRight` | an underfull node evened out with a sibling (Eager only) |
| `MergeLeaves`, `MergeInner` | two siblings became one; under OnlyWhenEmpty, an empty page left its parent |
| `RootCollapse` | the root had one child left, which became the root |
| `PageFree` | a page went on the tree's free list |

A no-op (inserting a key that exists, deleting one that doesn't) reports only its `Descend`
events, and the page shows a message instead of a story. The test
`EventsAccountForPages` checks after each of 10,000 random operations that
`pages == 1 + LeafSplit + InnerSplit + NewRoot - MergeLeaves - MergeInner - RootCollapse`,
so a missing or doubled event fails a test instead of showing a wrong animation.

## Architecture

```
  include/bptree/btree/btree.hpp   BTree<..., Observer>   observer_.on_event(e) at every step
            |                                             (NoopObserver: compiled out)
  tools/viz/session.hpp            viz::Session           Recorder observer: event + snapshot
            |                                             std::variant over 128 / 256 pages
  tools/viz/snapshot.hpp           take_snapshot()        reads page bytes (store.peek)
  tools/viz/json_writer.hpp        to_json()              ~100 lines, no library
  - - - - - - - - - - - - - - - - - - - - - - - - - - -   plain C++ above, tested natively
  tools/viz/bindings.cpp           embind Session         insert/erase/state -> JSON string
            |                                             Emscripten -> bptree_viz.{mjs,wasm}
  web/src/lib/controller.ts        session, operations, URL, crash recovery (no React)
  web/src/lib/player.ts            queue + history of steps (Back crosses operations)
  web/src/lib/layout.ts            positions of pages, keys and edges from a snapshot
  web/src/lib/explain.ts           one sentence per step
  web/src/components/*.tsx         React: controls, TreeCanvas (animated), step bar, stories
```

- **Logic outside React.** Everything under `web/src/lib/` is plain TypeScript with no DOM, so
  `node --test` runs it directly (Node 22.18+ strips the types; the code uses only erasable
  syntax, no enums). React reads the controller through `useSyncExternalStore`.
- **Zero cost when off.** The observer is a template parameter, like `Compare`, stored with
  `[[no_unique_address]]`; every emit site is under `if constexpr`, so with the default
  `NoopObserver` the tree has the same size and code as before (static_assert in
  `tests/unit/btree_trace_test.cpp`).
- **Snapshots read bytes.** In the middle of a split the tree is briefly not a valid B+ tree, and
  that is the moment worth showing. `take_snapshot` peeks at the pages without fixing them
  (`InMemoryPageStore::peek`, a tools-only door), walks from the root by each page's type byte,
  adds the pages of the current step that no parent points at yet, and follows the leaf chain.
  Pages freed mid-operation are skipped.
- **Assertions stay on in wasm.** The module is a Release build with `-UNDEBUG`, so
  `BPTREE_ASSERT` and `validate()` (run after every operation) are live. An assertion aborts the
  module; the page catches it, shows a link that reproduces it, starts a fresh instance and
  replays every operation before the failing one.

## Building

- **Emscripten 7.0.5** (emsdk tag `7.0.5`), sourced in every shell that builds the module:

  ```sh
  git clone https://github.com/emscripten-core/emsdk.git ~/emsdk
  cd ~/emsdk && ./emsdk install 7.0.5 && ./emsdk activate 7.0.5
  source ~/emsdk/emsdk_env.sh
  ```

- **Node 22.18 or newer** with npm, for the tests and the front end (React 19, TypeScript,
  Vite; versions in `web/package.json`, locked in `web/package-lock.json`).
- `cmake --workflow --preset wasm` configures with the Emscripten toolchain file
  (`$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake`), builds
  `bptree_viz.mjs` + `bptree_viz.wasm`, copies them to `web/wasm/` (ignored by git) and runs two
  ctest tests with Node: `viz_smoke` (`web/test/smoke.mjs`, the real module: build and drain
  trees, bad inputs, every scenario) and `web_unit` (`node --test web/test/*.test.mjs`: player,
  controller, layout, URL state, key parsing, explanations).
- `web/build.sh` runs that workflow, then `npm ci` (first time) and `npm run build`
  (`tsc --noEmit && vite build`) into `web/dist/`. Vite bundles the wasm module with the page;
  `base: './'` keeps every path relative, so the same files work at `localhost:8000/` and at
  `<user>.github.io/bptree/`.
- Sizes: `bptree_viz.wasm` 117 KB (35 KB gzipped), the page's JavaScript 253 KB (80 KB gzipped).
- The page must come over HTTP, not `file://` (browsers refuse to load modules and wasm from
  files). `web/serve.py` sends `application/wasm` and `Cache-Control: no-cache`.

## Publishing on GitHub Pages

`.github/workflows/pages.yml` builds everything on GitHub (Emscripten 7.0.5, the wasm tests,
`npm ci`, `vite build`) and publishes `web/dist/` at <https://lukapiljic.github.io/bptree/>
on every push to `main` (and by hand from the Actions tab).

To publish a fork, once:

1. The repo must be public, or on a plan that includes Pages for private repos.
2. Settings, Pages, Build and deployment, Source: **GitHub Actions**.
3. Push to `main` (or Actions, Pages, Run workflow). The `build` job takes a few minutes the
   first time (it downloads Emscripten, then caches it); `deploy` prints the URL.
4. Check: `curl -sI https://<user>.github.io/bptree/` returns 200, the page loads the tree, and
   the `.wasm` comes as `content-type: application/wasm` (GitHub Pages does this by default).

If Pages is not an option, `web/dist/` after `web/build.sh` is a plain static folder: upload it
to any static host (Cloudflare Pages or Netlify direct upload).

## Adding a scenario

Add an entry to `web/src/lib/scenarios.ts`:

```ts
{ id: 'my-story', title: 'Button text', blurb: 'One sentence under it.',
  pageSize: 128, policy: 'eager',          // or 256, 'lazy'
  setup: ins(1, 6),                        // replayed instantly
  ops: ins(7),                             // animated step by step
  expect: 'NewRoot' }                      // a TraceKind the animated part must emit
```

`cmake --workflow --preset wasm` replays every scenario on the real module and fails if the
animated part no longer emits `expect`, so a change to the tree that breaks a story breaks a
test, not just the picture.
