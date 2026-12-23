# docs/img

The tree pictures are made by `tools/btree_dot`, all on 128-byte pages (leaf capacity 6, inner
capacity 5 keys / 6 children) with keys 10, 20, 30, ... inserted in ascending order.

Build first (`cmake --workflow --preset debug`), then from the repo root:

## Insert

| File | Shows | Command |
|---|---|---|
| `leaf-split-before.svg` | root leaf full with 6 keys | `./build/debug/tools/btree_dot/btree_dot 6 asc 128 \| dot -Tsvg -o docs/img/leaf-split-before.svg` |
| `leaf-split-after.svg` | 7th key: first leaf split and first root split (height 2) | `./build/debug/tools/btree_dot/btree_dot 7 asc 128 \| dot -Tsvg -o docs/img/leaf-split-after.svg` |
| `inner-split-before.svg` | root inner node full (5 separators, 6 leaves), rightmost leaf full | `./build/debug/tools/btree_dot/btree_dot 26 asc 128 \| dot -Tsvg -o docs/img/inner-split-before.svg` |
| `inner-split-after.svg` | 27th key: leaf split, then inner split, then root split (height 3) | `./build/debug/tools/btree_dot/btree_dot 27 asc 128 \| dot -Tsvg -o docs/img/inner-split-after.svg` |
| `tree-20-asc.svg` | 20 keys ascending, the README picture | `./build/debug/tools/btree_dot/btree_dot 20 asc 128 \| dot -Tsvg -o docs/img/tree-20-asc.svg` |

## Delete

Made with the `erase=<list>` argument: the keys are inserted first, then the list is erased
left to right (`210-230` is 210, 220, 230). The erases before the last one only shape the
"before" tree; each "after" picture is its "before" command plus one more erase.

| File | Shows | Command |
|---|---|---|
| `leaf-redistribute-before.svg` | two leaves, 4 and 3 entries | `./build/debug/tools/btree_dot/btree_dot 7 asc 128 \| dot -Tsvg -o docs/img/leaf-redistribute-before.svg` |
| `leaf-redistribute-after.svg` | erase 70: the right leaf underflows, the left lends, 3 + 3, separator 40 | `./build/debug/tools/btree_dot/btree_dot 7 asc 128 erase=70 \| dot -Tsvg -o docs/img/leaf-redistribute-after.svg` |
| `leaf-merge-before.svg` | three leaves at the minimum (40 and 80 erased first) | `./build/debug/tools/btree_dot/btree_dot 11 asc 128 erase=40,80 \| dot -Tsvg -o docs/img/leaf-merge-before.svg` |
| `leaf-merge-after.svg` | erase 70: the middle leaf merges into the left one, separator 50 dropped | `./build/debug/tools/btree_dot/btree_dot 11 asc 128 erase=40,80,70 \| dot -Tsvg -o docs/img/leaf-merge-after.svg` |
| `inner-merge-before.svg` | height 3, the two right inner nodes at the minimum (2 keys each) | `./build/debug/tools/btree_dot/btree_dot 43 asc 128 erase=170,210-230,330,390 \| dot -Tsvg -o docs/img/inner-merge-before.svg` |
| `inner-merge-after.svg` | erase 380: a leaf merge, then an inner merge, root separator 330 pulled down | `./build/debug/tools/btree_dot/btree_dot 43 asc 128 erase=170,210-230,330,390,380 \| dot -Tsvg -o docs/img/inner-merge-after.svg` |
| `root-collapse-before.svg` | height 2, both leaves at the minimum | `./build/debug/tools/btree_dot/btree_dot 7 asc 128 erase=10 \| dot -Tsvg -o docs/img/root-collapse-before.svg` |
| `root-collapse-after.svg` | erase 20: the leaves merge, the root collapses, height 1 | `./build/debug/tools/btree_dot/btree_dot 7 asc 128 erase=10,20 \| dot -Tsvg -o docs/img/root-collapse-after.svg` |

Stale separators are fine: in the inner merge pictures the root still routes with 170 and the
merged node with 330, although both keys were erased. A separator only has to route
(`left keys < separator <= right keys`), and `validate()` checks exactly that, so erase never
rewrites a separator just because its key is gone.

Made with Graphviz `dot` 2.43 (Ubuntu). The layout may differ slightly with other versions; the
pages, keys and edges don't.

## Benchmarks

`bench/*.png` are made by [bench/plots/plot.py](../../bench/plots/plot.py) from the benchmark
JSON in `bench/results/`. Machine, conditions and commands: [bench/README.md](../../bench/README.md).

## Other

`visualizer.png` is a screenshot of [the visualizer](https://lukapiljic.github.io/bptree/?ps=128&mp=eager&ops=i10.i20.i30.i40.i50.i60.i70.i80.i90.i100.i110.i120.i130.i140.i150.i160.i170.i65),
and `logo.svg` is the project logo.
