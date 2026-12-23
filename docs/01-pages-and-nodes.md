# Pages and node layout

The byte-level foundation of the tree: ids, pages, a page store with RAII guards, and the layouts of
leaf and inner nodes. How the tree uses them is in
[Splits and merges](02-splits-and-merges.md). All numbers below come from the `static_assert`s in `tests/unit/node_test.cpp`, `page_test.cpp` and `types_test.cpp`.

## PageId: 16 + 48 bits

A `PageId` is one `std::uint64_t`: the upper 16 bits are the segment, the lower 48 bits the page
number. Nodes refer to each other by `PageId`, never by pointer, so a page can later live in any
buffer frame or on disk.

```
 63            48 47                                        0
 +----------------+------------------------------------------+
 |   segment      |              page number                 |
 +----------------+------------------------------------------+
```

Worked example: segment 3, page 42 is `0x0003'0000'0000'002A`.

- 2^48 pages x 4 KiB = 1 EiB per segment, and 65,536 segments.
- Page 0 of every segment is valid (it holds the metadata page), so "invalid" is the value
  with all bits set (`PageId::invalid()`). The last page number of every segment is therefore
  reserved (`kMaxPageNumber`). A page number with bit 48 set is rejected by an assert.
- The segment bits let two trees (or a tree and a heap file) share one buffer pool later.
- `Lsn` is the same kind of strong type (invalid = 0); it stays unused until there is a write-ahead log.

## The 32-byte page header

Every page starts with the same fixed header, whatever it stores. The compiler checks the size
and every offset (`static_assert`s in `page.hpp`). One shared header (instead of a generic page
header plus a node header) is simpler and keeps the offsets of a later page file and log constant;
fields like `level`, `count` and the sibling links are only meaningful for tree nodes, but they
cost nothing on other page types.

| Offset | Size | Field | Used for |
|---|---|---|---|
| 0 | 8 | `page_lsn` (`Lsn`) | reserved for the write-ahead log, zero today |
| 8 | 8 | `next_leaf` (`PageId`) | leaf chain: set by splits and merges, followed by scans |
| 16 | 8 | `prev_leaf` (`PageId`) | leaf chain, reverse scans |
| 24 | 4 | `checksum` (`uint32_t`) | reserved for page files, zero today |
| 28 | 2 | `count` (`uint16_t`) | number of used entries |
| 30 | 1 | `type` (`PageType`: Free 0, Meta 1, Inner 2, Leaf 3) | what the page stores, checked on every view |
| 31 | 1 | `level` (`uint8_t`) | distance to the leaves, 0 = leaf |

The three 8-byte fields come first so every field has its natural alignment and there is no hidden
padding. Fixed-width integers keep the format identical on every compiler, and a
`static_assert(std::endian::native == std::endian::little)` pins the byte order, because pages
are meant to be written to disk as raw bytes.

`Page<PageSize>` is `alignas(PageSize) std::array<std::byte, PageSize>`: a block that starts at a
multiple of its own size, which is what `O_DIRECT` buffers need. `PageSize` must be a power of
two, a multiple of 64 (the cache line) and at least 128.

## Leaf and inner layouts

Keys and values sit in separate arrays. A binary search only touches keys, so one 64-byte cache
line holds 8 `uint64_t` keys instead of 4 key/value pairs, and the search streams over fewer lines.

4 KiB page, 8-byte keys and values:

```
Leaf (254 entries)                        Inner (253 keys, 254 children)
offset                                    offset
    0 +----------------------+                0 +----------------------+
      | header (32 B)        |                  | header (32 B)        |
   32 +----------------------+               32 +----------------------+
      | keys[254]            |                  | keys[253]            |
      |   254 x 8 = 2032 B   |                  |   253 x 8 = 2024 B   |
 2064 +----------------------+             2056 +----------------------+
      | values[254]          |                  | children[254] (PageId)|
      |   254 x 8 = 2032 B   |                  |   254 x 8 = 2032 B   |
 4096 +----------------------+             4088 +----------------------+
                                                | unused tail (8 B)    |
                                           4096 +----------------------+
```

An inner node has one more child than keys: child `i` holds keys `k` with
`sep[i-1] <= k < sep[i]`. A key equal to a separator goes right, which matches the leaf split's copy-up (the
first key of a new right leaf becomes the separator).

### Capacity math

P = page size, K = key size, V = value size, I = size of a `PageId` (8 bytes):

```
leaf_cap  = floor( (P - 32)     / (K + V) )
inner_cap = floor( (P - 32 - I) / (K + I) )
```

| Page | Key | Value | Leaf capacity | Inner keys / children |
|---|---|---|---|---|
| 4096 B | `uint64_t` | `uint64_t` | 254 | 253 / 254 |
| 128 B | `uint64_t` | `uint64_t` | 6 | 5 / 6 |
| 4096 B | `std::array<char, 16>` | `uint64_t` | 169 | 169 / 170 |

At most 254 children per inner node (about 250 at a realistic fill) and 254 entries per leaf give
roughly 254 x 250 x 250 = 15.9 million keys at height 3 (at most 254^3 = 16.4 million) when nodes
are full. Random inserts leave them about 69% full, so 10 million such keys need height 4 (see
[Lookup](02-splits-and-merges.md#lookup)): a lookup reads 4 pages. The 128-byte pages (fanout 6) exist so the tests get deep trees
with only a few hundred keys.

The compiler checks each node with `leaf_layout_ok` / `inner_layout_ok`: it fits in the page, the
capacity is maximal (the unused tail is smaller than one more entry), it is standard layout and
trivially copyable, and its alignment does not exceed the page's. `kMinFill = kCapacity / 2` is
the minimum that erase keeps (rounded down for odd capacities).

### Binary search in a node

`lower_bound_slot(leaf, key, comp)` returns the first slot whose key is not less than `key`, a
value in `[0, count]`. `child_slot(inner, key, comp)` returns the child to follow, also in
`[0, count]`, using an upper bound over the separators. Both search only the used part
(`std::span` of the first `count` keys), because unused slots hold garbage or zeros.

Benchmark (`bench/micro/search_bench.cpp`, 254 `uint64_t` keys, probes cycling over hits and
misses): `std::lower_bound` on a plain array 6.6 ns, `lower_bound_slot` on a real leaf in a page
8.1 ns (median of 5 runs, laptop, CPU governor not pinned). That is one noisy run, not a
conclusion; an interleaved key/value layout was not benchmarked, so the cache-line argument
above is still a claim and not a measurement.

## Object lifetime: how page bytes become a node

A `LeafNode` object exists in a page only after something created it, and a plain
`reinterpret_cast` of the bytes does not do that. The rule (decided in
[ADR 0005](adr/0005-node-object-lifetime.md)):

- **Format once:** `format_leaf` / `format_inner` use placement-new into the page bytes and return
  the pointer placement-new gave. An array of `std::byte` may provide storage for other objects.
- **View later:** `as_leaf` / `as_inner` use `std::launder(reinterpret_cast<Node*>(bytes))`.
  `launder` creates nothing; it turns a pointer to the bytes into a pointer to the object that
  already lives there. Placement-new again would end that node and reset its keys to the default
  member initializers.
- **Check first:** the page type byte is read through `std::byte` and asserted, so viewing a leaf
  as an inner node dies in debug and asan builds.
- C++20's implicit object creation (P0593) covers `operator new`, `malloc` and `memcpy` for
  trivially copyable types like our nodes, but not `pread`. Once a frame is filled from
  disk, `std::start_lifetime_as<Node>` (C++23) is the clean answer. It is not in GCC 13.3 / Clang
  18, so a disk-backed store either needs a newer toolchain or reads into a scratch buffer and `memcpy`s.

## The page store seam

The tree only talks to something that satisfies `PageStoreFor<S, PageSize>` (a concept, so calls
resolve at compile time and can be inlined):

- `s.fix(id, mode)` and `s.allocate()` return a `PageGuard`; `s.free(id)` returns a page to the
  free list.
- `PageGuard<Store>` is move-only RAII: it calls `unfix` exactly once, so a page can never stay
  pinned by accident. It gives `bytes()` (read-only) and `writable_bytes()` (Write mode only).
- `InMemoryPageStore` keeps pages as `std::vector<std::unique_ptr<Page<PageSize>>>`. A plain
  `std::vector<Page>` would move every page when the vector grows, and every guard held at that
  moment would point into freed memory. The test `GuardSurvivesTheStoreGrowing` holds a guard,
  allocates many more pages and reads through the guard; with a plain vector ASan reports
  heap-use-after-free. That is also why buffer-pool frames never move.
- Misuse is caught by asserts (and death tests): double free, free while pinned, fix of a freed
  page, fix of an id from another segment, out-of-range ids.

A buffer manager can go behind the same concept; the tree code above it stays the same.
