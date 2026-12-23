# ADR 0003: Dereference returns `std::pair<Key, Value>` by value

- Status: Accepted
- Date: 2026-12-17
- Source: `include/bptree/btree/iterator.hpp`, see also
  [03-iterators.md](../03-iterators.md)

## Context

`std::map::iterator::operator*` returns `std::pair<const Key, Value>&`: a reference to the
element, which lives in a node that stays put until it is erased. The tree can't do that:

- A leaf stores its keys and values in **two separate arrays** (ADR 0005, `node_view.hpp`), so
  there is no `pair` object anywhere in the page to refer to.
- The page is only safe while it is fixed. After `++` crosses into the next leaf the old guard
  is gone, and in a buffer pool the frame may hold a different page a moment later. A reference that
  outlives the step would read someone else's bytes. A sanitizer may not catch it, because the
  memory is valid, just reused.
- Entries shift inside a page on every insert and erase (iterator.hpp, rule 1), so even a pinned
  page does not keep an entry at a fixed address.

The key and value types are `FixedSizeKey` / `FixedSizeValue`: trivially copyable and small
(8 bytes for the u64 trees, at most a few dozen bytes for fixed-width strings). Copying one
entry costs about as much as reading it.

## Decision

1. **`*it` returns `std::pair<Key, Value>` by value.** `reference` is `value_type`, a prvalue.
   Structured bindings work: `for (const auto& [k, v] : tree.range(lo, hi))` binds to the
   temporary, which lives for the loop body.
2. **`it->first` goes through a small proxy** (`detail::ArrowProxy`): it holds the pair and its
   own `operator->` points into itself. The proxy lives until the end of the full expression, so
   `it->first` works and a pointer kept from `it->` does not.
3. **`it.key()` and `it.value()` read one field** without building the pair. The range sentinel
   compares `it.key()` against `hi`, so a scan never builds a pair just to stop.
4. **The iterator is a constant iterator**, like `std::set`'s: values change through
   `insert_or_assign`, never through `*it`.
5. **`iterator_category` is `std::input_iterator_tag`, `iterator_concept` is
   `std::bidirectional_iterator_tag`.** C++20 iterator concepts allow a prvalue reference
   (`std::views::iota` does the same). The legacy C++17 forward category requires
   `reference` to be `value_type&`, so the legacy tag has to say input, and old code that
   dispatches on the category takes its single-pass path.

## Alternatives

| Alternative | How it works | Why not |
|---|---|---|
| Reference into the page | Store a real `pair` per slot and hand out `pair&`. | Changes the leaf layout: keys interleaved with values, so the binary search walks twice the bytes, and the reference still dangles after the next `++` or any write. Unsafe in exactly the way a buffer pool makes invisible. |
| A proxy reference (`EntryRef { const Key& key; Value& value; }`) | `*it` returns a small struct of references into the page, like `std::vector<bool>::reference` or `zip_view`. | Avoids the copy for big values, but the references dangle just like a `pair&` once the leaf is unfixed, and it is a second type every caller has to learn (no `auto [k, v] = *it` with a plain `pair`). It only pays off for large values, which this tree is not meant for (a node must hold at least 4 entries, so a value is at most about a quarter of a page). |
| Return only the key, a separate `value()` | `*it` is the key, as in a set. | Breaks the map-like `for (auto [k, v] : ...)` that every test and the REPL use. `key()` / `value()` exist anyway for the cases that need one field. |

## Consequences

- **No dangling references from the iterator, by construction.** Whatever a caller keeps from
  `*it` is its own copy.
- **One copy per dereference.** For 8-byte keys and values that is two loads. The batch
  `scan(lo, hi, callback)` exists for the cases where even that matters: it hands out
  `std::span`s over the leaf's own arrays, valid during the callback only. For long
  scans it is clearly faster per key than the iterator; for short ones the descent dominates and
  it makes little difference (numbers in
  [docs/03](../03-iterators.md#the-batch-interface-scanlo-hi-callback)).
- **Writes through the iterator are impossible**: `it->second = x` does not compile (the proxy
  is `const`). That is the intent: an in-place write would bypass the modification counter.
- **Legacy algorithms see an input iterator.** C++17 code that tag-dispatches on
  `iterator_category` takes the single-pass path. `std::ranges` algorithms use
  `iterator_concept` and see the full bidirectional iterator. The legacy `std::prev` and
  `std::advance(it, -n)` therefore do not work; `--it`, `std::ranges::prev` and
  `std::ranges::advance` do.
