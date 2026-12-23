<p align="center">
  <img src="docs/img/logo.svg" alt="bptree logo: a root page over two linked leaf pages" width="112">
</p>

<h1 align="center">Disk-Oriented B+ Tree and Storage Engine</h1>

<p align="center">
  A B+ tree in C++20 whose nodes are fixed-size pages,<br>
  built so it can move onto disk behind a buffer pool without a rewrite.
</p>

<p align="center">
  <a href="https://lukapiljic.github.io/bptree/"><b>Try it in your browser</b></a>
</p>

<p align="center">
  <a href="https://github.com/LukaPiljic/bptree/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/LukaPiljic/bptree/actions/workflows/ci.yml/badge.svg"></a>
  <img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-34d399?labelColor=0b1411">
  <img alt="CMake 3.25+" src="https://img.shields.io/badge/CMake-3.25%2B-34d399?labelColor=0b1411">
  <img alt="374 tests" src="https://img.shields.io/badge/tests-374-34d399?labelColor=0b1411">
  <img alt="WebAssembly visualizer" src="https://img.shields.io/badge/visualizer-WebAssembly-34d399?labelColor=0b1411">
</p>

<p align="center">
  <a href="#quick-start">Quick start</a> ·
  <a href="#watch-it-in-a-browser">Visualizer</a> ·
  <a href="#benchmarks">Benchmarks</a> ·
  <a href="#documentation">Docs</a>
</p>

---

[![The visualizer: a B+ tree on 128-byte pages, one step of an insert](docs/img/visualizer.png)](https://lukapiljic.github.io/bptree/)

*The visualizer runs this C++ tree, compiled to WebAssembly.*

> **Status:** the tree is complete and runs in memory. The page file, buffer pool and write-ahead
> log that would put it on disk are [designed](docs/design.md#planned-pages-on-disk) but not
> implemented.

## Highlights

- **Pages, not pointers.** Every node is a fixed-size page addressed by a `PageId`, with a
  32-byte header (LSN, checksum, type, level, count, leaf links) and compile-time capacities.
  The tree talks to a `PageStore` through fix / unfix / allocate / free, so swapping the
  in-memory store for a disk-backed buffer pool does not touch the tree.
- **The full algorithm.** Leaf splits copy the separator up, inner splits move it up, the root
  splits and collapses; erase borrows from a sibling or merges, under two policies (`Eager`
  and `OnlyWhenEmpty`), and freed pages go on a free list.
- **STL-style access.** Bidirectional iterators, `find`, `lower_bound`, `upper_bound`,
  `range(lo, hi)`, reverse scans over the leaf chain, a faster `scan(lo, hi, callback)`, and
  `stats()` (height, fill per level, bytes per key).
- **Checked hard.** `validate()` checks every invariant (in debug builds), differential tests
  replay seeded random workloads against `std::map`, and the CI workflow builds with GCC and
  Clang under ASan and UBSan, with clang-tidy and `-Werror`.
- **Measured.** Benchmarks against `std::map` from 10^4 to 10^7 keys, plus a fill-factor and a
  merge-policy experiment, each with the setup needed to reproduce it.
- **Visible.** The same tree, compiled to WebAssembly, animates every split, borrow, merge and
  root change in the browser.

## Quick start

Needs GCC or Clang with C++20 (CI uses GCC 13 and Clang 18), CMake 3.25 or newer and Ninja.
GoogleTest and Google Benchmark are fetched by CMake.

```sh
cmake --workflow --preset debug      # configure, build and run all 374 tests
```

Workflow presets (configure, build, test in one command): `debug`, `release`, `asan` (ASan +
UBSan) and `wasm` (the visualizer). `bench` and `tsan` are configure and build presets
(`cmake --preset bench && cmake --build --preset bench`). With GCC 13 on Ubuntu 24.04, TSan
fails with "unexpected memory mapping" under the default address randomization; wrap the build
and the tests in `setarch "$(uname -m)" -R` (the build runs the test binary to list its tests),
or use Clang.

Try the tree by hand in the REPL ([tools/repl](tools/repl/README.md)):

```sh
printf 'fill 1000 asc\nstats\nscan 0 100 5\n' | ./build/debug/tools/repl/bptree_repl
```

## Usage

The tree is header-only. Link the CMake target `bptree::btree`
([how](include/bptree/README.md)) and include `bptree/btree/btree.hpp`:

```cpp
bptree::InMemoryPageStore<4096> store{1};
auto tree = bptree::BTree<std::uint64_t, std::uint64_t>::create(store);
tree.insert(42, 4200);

for (const auto& [k, v] : tree.range(10, 100)) { /* keys in [10, 100), in order */ }
if (auto it = tree.find(42); it != tree.end()) { /* it->second == 4200 */ }
for (auto it = tree.rbegin(); it != tree.rend(); ++it) { /* largest key first */ }
std::cout << tree.stats();  // height, nodes and fill per level, bytes per key
```

## Watch it in a browser

**<https://lukapiljic.github.io/bptree/>** runs this exact tree, compiled to WebAssembly.
Insert and delete keys (or 1, 2, 5 or 10 random ones) and step through the descent, the change in
the leaf, and every split, borrow, merge and root change on the way up, with one sentence per
step. Keys move between pages as the tree changes, pages are drawn to scale, and the address
bar holds the tree, so a link replays it (up to 300 operations).

To run it locally you need [Emscripten 7.0.5](docs/04-visualizer.md#building) and Node 22.18 or
newer:

```sh
source ~/emsdk/emsdk_env.sh
web/build.sh                  # the wasm module and its tests, then the site in web/dist/
web/serve.py                  # open http://localhost:8000
```

A GitHub Pages workflow publishes the site on every push to `main`. How it works:
[docs/04-visualizer.md](docs/04-visualizer.md).

## How erase shrinks the tree

![height 2, both leaves at the minimum](docs/img/root-collapse-before.svg)
![after erasing 20: the leaves merge and the merged leaf is the new root](docs/img/root-collapse-after.svg)

*Erasing 20 underflows the left leaf. Neither sibling can lend, so the two leaves merge, and the
root, left with no separator, collapses: the tree only gets shorter at the root. More pictures
in [docs/02-splits-and-merges.md](docs/02-splits-and-merges.md#erase).*

## Architecture

![a tree on 128-byte pages after inserting 10, 20, ..., 200 in order](docs/img/tree-20-asc.svg)

*20 keys on 128-byte pages, drawn by `tools/btree_dot`: an inner node with separators over
leaves linked left to right (dashed).*

```
  BTree<Key, Value, ...>     insert / erase / find / range / scan / validate
        |   fix, unfix, allocate, free        (the PageStore seam)
  PageStore                  today: InMemoryPageStore
        |                    planned: a buffer pool over a page file
  disk + write-ahead log     planned: logging and crash recovery
```

The tree reaches its nodes only through the page store: it fixes a page, reads or writes it
through a guard, and unfixes it. That is what lets it run entirely in memory today and
on disk later. The full design is in [docs/design.md](docs/design.md), and the
decisions behind it are in the [ADRs](docs/adr/README.md).

## Testing

- **Unit tests** for the page layout, lookup, every kind of split, borrow and merge, the free
  list, iterators, bounds, range scans, and the split and merge policies
  ([tests/unit](tests/unit)).
- **Invariant checker:** `validate()` walks the tree and checks key order against the
  separators, levels, fill, the leaf chain in both directions, and that every page is either
  in the tree or on the free list.
- **Differential tests** replay seeded random insert and erase workloads against `std::map` on
  small pages, where splits and merges happen often ([tests/property](tests/property)).
- **Sanitizers and lint:** the `asan` preset builds with ASan and UBSan; the CI workflow runs GCC
  and Clang in debug, release and sanitized builds, plus clang-format and clang-tidy.

## Benchmarks

The tree (4 KiB pages, in memory) against `std::map<uint64_t, uint64_t>`, both running the same
workload code with the same keys and seed, 10^4 to 10^7 keys. Intel Core Ultra 7 255H, one
P-core (`taskset`), GCC 13.3 `-O3`, 10 repetitions with random interleaving. The median is the
point, min to max the error bar. The CPU governor was `powersave` and the machine a desktop
in use, so small differences are noise. Full conditions, the table and the commands:
[bench/README.md](bench/README.md).

![point lookup, key present: tree and std::map, ns per lookup by size](docs/img/bench/lookup-hit.png)
![range scan of 10,000 keys: ns per key, iterator, scan(callback), reverse, std::map](docs/img/bench/scan-10000.png)

- Up to 10^5 keys most of the data fits in cache and the two are close: `std::map` is ahead at
  10^4 (clearly for random inserts, 66 against 88 ns), the tree for lookups and erases at 10^5.
  Ascending inserts are faster in the tree at every size (they always land in the same leaf).
- At 10^6 and 10^7 keys the tree is about 2.2× faster for random inserts, 3.4 to 4.2× for lookups
  and 2.5× for erases: 3 to 4 page visits (height 3 at 10^6, 4 at 10^7) instead of about 23 scattered
  nodes.
- Scans are where the layout shows: 6 to 114× faster than `std::map` (filled in random order,
  so its nodes are scattered), and `scan(callback)` roughly halves the iterator's time again for
  long scans.
- About 23 bytes per key requested, against 48 for a map node. In real memory the gap is smaller,
  47 against 64, because of how `malloc` handles page-aligned blocks.

More plots (insert, erase, misses, memory) are in [docs/img/bench](docs/img/bench).

## Documentation

Everything is indexed in [docs/](docs/README.md).

| Topic | Where |
|---|---|
| Design overview | [docs/design.md](docs/design.md) |
| Pages and node layout | [docs/01-pages-and-nodes.md](docs/01-pages-and-nodes.md) |
| Splits and merges, with the merge-policy experiment | [docs/02-splits-and-merges.md](docs/02-splits-and-merges.md) |
| Iterators and range scans, with the fill-factor experiment | [docs/03-iterators.md](docs/03-iterators.md) |
| The browser visualizer | [docs/04-visualizer.md](docs/04-visualizer.md) |
| Decision records | [docs/adr](docs/adr/README.md) |
| Benchmarks: machine, conditions, how to reproduce | [bench/README.md](bench/README.md) |
| Tests | [tests/README.md](tests/README.md) |
| Tools: REPL, Graphviz, experiments | [tools/README.md](tools/README.md) |

## License

[MIT](LICENSE). The published visualizer also contains React, two fonts and the Emscripten runtime
under their own licenses, listed in
[third-party-notices.txt](web/public/third-party-notices.txt).

## Author

Created by [Luka Piljic](https://github.com/LukaPiljic).
