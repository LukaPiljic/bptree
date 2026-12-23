# Architecture decision records

One short file per big choice: context, decision, alternatives, consequences.

| Record | Decision |
|---|---|
| [0001](0001-page-native-tree.md) | Nodes are fixed-size pages from the start, behind an in-memory page store |
| [0002](0002-forward-iterator-pins-on-copy.md) | Iterators are copyable, and a copy pins its leaf again |
| [0003](0003-dereference-returns-pair-by-value.md) | `*it` returns a `std::pair` by value, not a reference into the page |
| [0005](0005-node-object-lifetime.md) | Nodes are created in page bytes with placement-new and viewed with `std::launder` |
| [0006](0006-path-stack-and-reactive-splits.md) | A path stack of page ids instead of parent pointers, and reactive 50/50 splits |
| [0007](0007-delete-merge-policy-and-free-list.md) | Even-out redistribution, a merge policy stored in the meta page, a free list owned by the tree |
| [0008](0008-wasm-visualizer.md) | The visualizer runs the real tree as WebAssembly, fed by a compile-time observer |

Number 0004 is reserved for error handling in a disk-backed store.
