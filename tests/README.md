# Tests

```sh
cmake --workflow --preset debug     # everything
ctest --preset debug -L property    # only the differential tests
```

| Layer | Where | What it checks |
|---|---|---|
| Unit tests | [`unit/`](unit) | GoogleTest, one file per component: page ids, the page store and guards, node layout and search, every kind of split, borrow and merge, the free list, iterators, bounds, ranges, scans, policies, `stats()`, the trace events and the visualizer's session |
| Invariant checker | `BTree::validate()` | after the operations that change structure in the unit tests, and every N operations in the differential tests (10 on small pages, 1,000 on 4 KiB); checks only in debug builds |
| Differential tests | [`property/`](property) | seeded random workloads on the tree and on `std::map`, every result compared |
| Shared helpers | [`support/`](support) | page census, pin accounting, tree walks |

Unit-test trees are built page by page with `unit/tree_builder.hpp` and `unit/hand_built_tree.hpp`,
so a test can start from exactly the shape it needs.

## Differential tests

- A random mix of insert, erase, lookups, ranges and scans under both merge policies, plus workloads
  that shrink the tree on purpose: drains in three orders, grow and shrink cycles, range erase, a
  steady state and a tiny key range.
- Pages of 128 and 256 bytes force deep trees with few keys; 4 KiB covers the real page size.
- The seed and configuration are printed before each run, so a failure can be replayed.

| Variable | Effect |
|---|---|
| `BPTREE_SEED` | run only this seed instead of the committed set |
| `BPTREE_OPS` | operations per run |
| `BPTREE_CHECK_EVERY` | how often the full check runs |

A long local run:

```sh
cmake --workflow --preset asan
BPTREE_SEED=42 BPTREE_OPS=1000000 \
    ./build/asan/tests/property/bptree_property_tests --gtest_filter='*Uniform*'
```

More on what these tests do and do not prove:
[docs/02-splits-and-merges.md](../docs/02-splits-and-merges.md#testing).
