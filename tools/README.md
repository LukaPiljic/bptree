# Tools

| Tool | What it does |
|---|---|
| [`repl/`](repl/README.md) | a small shell over one tree: insert, get, delete, scan, dump, stats |
| [`btree_dot/`](btree_dot) | prints a tree as Graphviz: one box per page, edges to children, the leaf chain dashed. Every tree picture in the docs comes from it ([commands](../docs/img/README.md)) |
| [`merge_policy_experiment/`](merge_policy_experiment) | pages, free pages and leaf fill under delete-heavy workloads, for both merge policies ([data](../docs/data/README.md#merge-policy-spacecsv)) |
| [`viz/`](viz) | the tree compiled to WebAssembly for the browser visualizer ([docs](../docs/04-visualizer.md)) |

All but `viz/` are built by the normal presets:

```sh
cmake --workflow --preset debug
./build/debug/tools/btree_dot/btree_dot 20 asc 128 | dot -Tsvg -o tree.svg
```
