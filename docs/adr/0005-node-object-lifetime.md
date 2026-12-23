# ADR 0005: Nodes in page bytes: placement-new on format, launder on view

- Status: Accepted
- Date: 2026-12-15
- Source: `include/bptree/btree/node_view.hpp`, see also
  [01-pages-and-nodes.md](../01-pages-and-nodes.md)

## Context

A page is `std::array<std::byte, PageSize>` (`Page<PageSize>`). A tree node is a struct
(`LeafNode`, `InnerNode`) that is supposed to live inside those bytes, so the tree can write
`leaf->keys[i]` instead of computing byte offsets by hand.

C++ has an object model: an object exists only after something created it. Bytes that happen to
look like a `LeafNode` are not a `LeafNode`, and reading them through a `LeafNode*` is formally
undefined behaviour. The common shortcut, `reinterpret_cast<LeafNode*>(page.data())`, works on
every compiler people use, but the standard only blesses it in some cases:

- An array of `std::byte` / `unsigned char` can provide storage for other objects.
- Since C++20 (P0593), some operations implicitly create objects of implicit-lifetime types
  (trivially copyable aggregates like our nodes qualify) when that makes the program defined:
  `operator new`, `malloc`, `memcpy`, and starting the lifetime of a byte array.
- `std::launder` does not create anything. It turns "pointer to the bytes" into "pointer to the
  object that already lives there".
- `pread` is not on that list. When a buffer frame is filled from disk, nothing officially creates
  the node objects.

Why this matters for the project: a wrong offset or a bad cast in page code does not crash, it
silently corrupts a neighbouring field. Having an explicit, reviewed rule for "how bytes become a
node" is cheaper than debugging that later.

## Decision

1. **Create once, with placement-new.** `format_leaf(bytes)` and `format_inner(bytes, level)` run
   `::new (bytes.data()) Node{}` (value-initialisation, so the keys, values and header start
   zeroed with the defaults), then set `header.type` (and `level` for inner nodes). They return the
   pointer placement-new gave back. This is called once per page lifetime: when a page is
   allocated or reused.
2. **View later, with launder.** `as_leaf(bytes)` / `as_inner(bytes)` (plus `const` overloads) do
   `std::launder(reinterpret_cast<Node*>(bytes.data()))`. They never placement-new again: a second
   `new Node` would end the node there and run the default member initializers again, resetting
   the keys.
3. **Check before the cast.** The page type is read through `std::byte` (which may alias anything,
   no cast needed) and `BPTREE_ASSERT`ed against the expected type. A leaf viewed as an inner node
   fails loudly in debug and asan builds. `format_*` also asserts that the address is aligned for
   the node type.
4. **One suppression per cast.** Each `reinterpret_cast` carries a local
   `NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)` that points to this ADR. The
   same goes for the placement-new lines (`cppcoreguidelines-owning-memory`: the store owns the
   bytes, placement-new does not allocate). The check stays enabled everywhere else.
5. **Plan for a disk-backed store.** After `pread` fills a frame, the buffer manager must make the objects exist
   again. Preferred: `std::start_lifetime_as<Node>(frame_bytes)` (C++23), which says exactly
   "these bytes now are a `Node`, keep their values". It is not available with the toolchain used
   here (GCC 13.3 and Clang 18 with its libc++/libstdc++ headers have no `start_lifetime_as`), so
   check the toolchain first. If it is still missing, the buffer manager either reads into a scratch buffer
   and `memcpy`s into the frame (memcpy implicitly creates objects, at the cost of one copy), or
   documents the implicit-creation argument for its `pread` path in one place.

## Alternatives

| Alternative | How it works | Why not (now) |
|---|---|---|
| Bare `reinterpret_cast` | `reinterpret_cast<Node*>(bytes.data())` and nothing else. | Very common and works in practice, but it is formally shaky and gives nothing that documents where the object came from. launder after a real creation costs nothing at runtime. |
| `memcpy` / `std::bit_cast` accessors per field | Never form a `Node*`; read and write each field with `memcpy` at its offset. | Always defined and compiles to the same loads, but no `node->keys[i]` syntax, no `std::span` over the keys for `std::ranges::lower_bound`, and a lot of boilerplate for every field. Kept in mind as the fallback if a compiler ever miscompiles the launder path. |
| `std::start_lifetime_as` everywhere | Use the C++23 function for every view as well as for `pread`. | The right tool, but not available in this toolchain and the project builds as C++20. To be adopted for `pread` once it is. |

## Consequences

- `format_*` is called exactly once per page lifetime. The page store's `allocate()` zero-fills a
  page, and the next `format_*` reuses the storage, which ends the previous node and starts the
  new one. A page
  that was allocated but never formatted has type `Free` and `as_leaf` / `as_inner` assert.
- There is one suppression per cast (today 8 `reinterpret_cast` and 4 placement-new, in
  `node_view.hpp` and `meta.hpp`). A reviewer can grep
  `NOLINT` and find every place where bytes become objects.
- The in-memory store is fully covered: every node there was created by `format_*`, so
  `launder` is well defined, and ASan + UBSan (alignment check) run on it in CI.
- A disk-backed store has an explicit task: after `pread`, call `start_lifetime_as` (or the memcpy fallback) before
  the first `as_leaf` / `as_inner` on that frame. This ADR is the place to look when that comes up.
- Node types must stay trivially copyable and standard layout. The `FixedSizeKey` /
  `FixedSizeValue` concepts and `leaf_layout_ok` / `inner_layout_ok` `static_assert`s enforce that,
  and it is what makes both implicit object creation and a plain byte copy to disk valid.
