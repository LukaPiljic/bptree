# The library

Header-only, everything in the namespace `bptree`. One CMake target per folder, linked in one
direction: `bptree::btree` → `bptree::page` → `bptree::common`.

| Folder | What is in it |
|---|---|
| [`common/`](common) | `PageId` (16-bit segment, 48-bit page number), `Lsn`, assertion macros, the default page size |
| [`page/`](page) | `Page`, the 32-byte `PageHeader`, the RAII `PageGuard`, the `PageStoreFor` concept and `InMemoryPageStore` |
| [`btree/`](btree) | `BTree`, node layouts and node search, the meta page, iterators and ranges, `stats()`, merge and split policies, the trace observer, Graphviz output |

Nothing above `page/` knows where pages live. All three targets share the `include/` root, so the
build does not stop a wrong include; the direction is kept by convention
([ADR 0001](../../docs/adr/0001-page-native-tree.md)).

To use the tree in another CMake project, add this repository as a subdirectory (or with
`FetchContent`) and link `bptree::btree`:

```cmake
set(BPTREE_BUILD_TESTS OFF)
set(BPTREE_BUILD_TOOLS OFF)
add_subdirectory(bptree)
target_link_libraries(my_app PRIVATE bptree::btree)
```
