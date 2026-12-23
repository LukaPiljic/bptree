//
// Created by luka-piljic on 15/12/2026.
//

#pragma once

#include <algorithm>
#include <array>
#include <bptree/btree/concepts.hpp>
#include <bptree/btree/iterator.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/node.hpp>
#include <bptree/btree/node_search.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/btree/range.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/btree/stats.hpp>
#include <bptree/btree/trace.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/common/config.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <bptree/page/page.hpp>
#include <bptree/page/page_guard.hpp>
#include <bptree/page/page_store.hpp>
#include <cinttypes>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace bptree {

// What a scan() callback returns to go on or to stop early. A callback may also return void,
// which means Continue.
enum class ScanStep : std::uint8_t { Continue, Stop };

namespace test {
struct BTreeAccess;  // unit tests reach the private page helpers through this (tests only)
}  // namespace test

// A B+ tree over fixed-size keys and values, stored entirely in pages of a Store.
//
// Ownership: the tree does NOT own the store. The caller keeps the store alive for as long as
// the tree exists (one store may later serve several trees).
//
// State: all tree state (root, height, size) lives in the meta page (page 0 of the store's
// segment). The tree object only remembers where that page is, so open() can
// pick up a tree that is already in the store.
//
// Height convention: a tree whose root is a leaf has height 1. The root's level is always
// height - 1, and leaves are level 0.
//
// Free pages: pages the tree no longer needs (merged away) go on the tree's own
// free list, threaded through the free pages, head in the meta page. Splits take pages from
// there before they ask the store for new ones. The tree never calls store.free(): its pages
// stay in its segment, so a reopened tree still finds them. store.free() remains the
// way to hand pages back to the store as a whole, for example when a tree is dropped.
//
// Exceptions: if the store's allocate() throws while an insert is splitting (std::bad_alloc from
// the in-memory store), the tree may be left inconsistent and must not be used any more. A
// disk-backed store will need a real error path here.
template <FixedSizeKey Key, FixedSizeValue Value,
          std::strict_weak_order<Key, Key> Compare = std::less<Key>,
          std::size_t PageSize = kDefaultPageSize,
          PageStoreFor<PageSize> Store = InMemoryPageStore<PageSize>, class Observer = NoopObserver>
    requires TreeObserver<Observer, Key>
class BTree {
   public:
    using key_type = Key;  // std::map-style names, for generic test and tool code
    using mapped_type = Value;
    using key_compare = Compare;
    using store_type = Store;
    using observer_type = Observer;
    static constexpr std::size_t kPageSize = PageSize;

    using Leaf = LeafNode<Key, Value, PageSize>;
    using Inner = InnerNode<Key, PageSize>;

    // Constant iterators only (like std::set): *it is a pair by value, see iterator.hpp.
    using iterator = BTreeIterator<BTree>;
    using const_iterator = iterator;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = reverse_iterator;
    using sentinel = RangeSentinel<BTree>;
    using range_type = std::ranges::subrange<iterator, sentinel>;
    using value_type = std::pair<Key, Value>;

    static_assert(sizeof(Key) <= std::numeric_limits<std::uint16_t>::max());
    static_assert(sizeof(Value) <= std::numeric_limits<std::uint16_t>::max());

    // The comparator the tree orders its keys by (a copy, as std::map::key_comp returns).
    [[nodiscard]] Compare key_comp() const { return comp_; }

    // New tree in a fresh store: page 0 becomes the meta page, page 1 an empty root leaf.
    // The merge and split policies are fixed for the tree's lifetime and stored in the meta
    // page. SplitPolicy::Half stays the default: it is the textbook shape every picture and
    // test of splits and merges was drawn for; RightmostAppend is the opt-in for append-heavy keys
    // (see split_policy.hpp and the fill-factor numbers in docs/03-iterators.md).
    [[nodiscard]] static BTree create(Store& store, MergePolicy policy = MergePolicy::Eager,
                                      SplitPolicy split = SplitPolicy::Half, Compare comp = {},
                                      Observer observer = {}) {
        auto meta_guard = store.allocate();
        BPTREE_ASSERT(meta_guard.id() == meta_page_id(store.segment()),
                      "create() needs a fresh store: the meta page must be page 0");
        auto root_guard = store.allocate();
        (void)format_leaf<Key, Value>(root_guard.writable_bytes());

        MetaNode* meta = format_meta(meta_guard.writable_bytes());
        meta->key_size = static_cast<std::uint16_t>(sizeof(Key));
        meta->value_size = static_cast<std::uint16_t>(sizeof(Value));
        meta->root = root_guard.id();
        meta->height = 1;
        meta->size = 0;
        meta->merge_policy = policy;
        meta->split_policy = split;
        return BTree{store, meta_guard.id(), comp, std::move(observer)};
    }

    // Existing tree: reads page 0 of the store's segment and checks it was written by a tree
    // of this exact shape (assertions, so in debug builds only; release trusts the page).
    // Remembers nothing but the meta page's id.
    [[nodiscard]] static BTree open(Store& store, Compare comp = {}, Observer observer = {}) {
        const PageId meta_id = meta_page_id(store.segment());
        {
            auto guard = store.fix(meta_id, Mode::Read);
            const MetaNode& meta = *as_meta(guard.bytes());  // asserts the type byte
            BPTREE_ASSERT(meta.magic == kMetaMagic, "page 0 has the wrong magic: not a B+ tree");
            BPTREE_ASSERT(meta.format_version == kMetaFormatVersion,
                          "meta page has an unknown format version");
            BPTREE_ASSERT(meta.page_size == PageSize, "tree was written with another page size");
            BPTREE_ASSERT(meta.key_size == sizeof(Key), "tree was written with another key size");
            BPTREE_ASSERT(meta.value_size == sizeof(Value),
                          "tree was written with another value size");
            BPTREE_ASSERT(meta.merge_policy == MergePolicy::Eager ||
                              meta.merge_policy == MergePolicy::OnlyWhenEmpty,
                          "meta page has an unknown merge policy");
            BPTREE_ASSERT(meta.split_policy == SplitPolicy::Half ||
                              meta.split_policy == SplitPolicy::RightmostAppend,
                          "meta page has an unknown split policy");
        }
        return BTree{store, meta_id, comp, std::move(observer)};
    }

    // Two trees on one meta page would be a bug, so no copies. Moving hands the tree over.
    BTree(const BTree&) = delete;
    BTree& operator=(const BTree&) = delete;
    BTree(BTree&&) noexcept = default;
    BTree& operator=(BTree&&) noexcept = default;
    ~BTree() = default;

    [[nodiscard]] std::uint64_t size() const { return read_meta().size; }
    [[nodiscard]] bool empty() const { return size() == 0; }
    [[nodiscard]] std::uint32_t height() const { return read_meta().height; }
    [[nodiscard]] MergePolicy merge_policy() const { return read_meta().merge_policy; }
    [[nodiscard]] SplitPolicy split_policy() const { return read_meta().split_policy; }

    // Read-only introspection for tests and tools (btree_dot): walk the pages from here.
    [[nodiscard]] PageId root_id() const { return read_meta().root; }
    [[nodiscard]] PageId meta_id() const noexcept { return meta_id_; }
    [[nodiscard]] const Store& store() const noexcept { return *store_; }

    // The observer the tree reports its structural changes to (trace.hpp), so a test or tool
    // can read what it recorded.
    [[nodiscard]] Observer& observer() noexcept { return observer_; }
    [[nodiscard]] const Observer& observer() const noexcept { return observer_; }

    [[nodiscard]] std::optional<Value> get(const Key& key) const {
        Guard guard = find_leaf(key);
        const Leaf* leaf = as_leaf<Key, Value>(guard.bytes());
        const std::size_t slot = lower_bound_slot(*leaf, key, comp_);
        if (!key_at(*leaf, slot, key)) {
            return std::nullopt;
        }
        return leaf->values.at(slot);
    }

    [[nodiscard]] bool contains(const Key& key) const { return get(key).has_value(); }

    // ---- iteration -----------------------------------------------------------------------

    // The first key: down children[0] from the root to the leftmost leaf, one page fixed at a
    // time, keeping only the leaf. An empty tree (a root leaf with 0 keys) gives end().
    [[nodiscard]] iterator begin() const {
        const MetaNode meta = read_meta();
        Guard guard = store_->fix(meta.root, Mode::Read);
        for (std::size_t level = meta.height - 1U; level > 0; --level) {
            const PageId child = as_inner<Key>(guard.bytes())->children.at(0);
            guard = store_->fix(child, Mode::Read);  // fix the child, then unfix the parent
        }
        return iterator{*this, std::move(guard), 0};
    }

    // Fixes nothing.
    [[nodiscard]] iterator end() const noexcept { return iterator{*this}; }

    // The classic reverse API. std::reverse_iterator stores the position one past the element
    // and dereferences a decremented COPY, so every *rit is one more fix of the same leaf.
    // Correct, but it costs; std::views::reverse(tree) does the same.
    [[nodiscard]] reverse_iterator rbegin() const noexcept { return reverse_iterator{end()}; }
    [[nodiscard]] reverse_iterator rend() const { return reverse_iterator{begin()}; }

    // The first key not less than `key`. One descent (find_leaf), but the leaf guard is kept
    // and handed to the iterator instead of being dropped.
    //
    // The leaf the descent reaches is not always the leaf that holds the answer: if every key
    // in it is less than `key`, the slot equals the leaf's count and the answer is the first
    // key of a later leaf. That is real, not theoretical: separators only route, and after
    // an erase a separator may name a key that no longer exists, so a leaf can end below a
    // key that still routes to it. The iterator's constructor steps on like ++ does.
    [[nodiscard]] iterator lower_bound(const Key& key) const {
        Guard guard = find_leaf(key);
        const std::size_t slot = lower_bound_slot(*as_leaf<Key, Value>(guard.bytes()), key, comp_);
        return iterator{*this, std::move(guard), slot};
    }

    // The first key greater than `key`. Same descent; equal keys sit in the leaf the descent
    // reaches (or not at all), so upper_bound_slot there is enough.
    [[nodiscard]] iterator upper_bound(const Key& key) const {
        Guard guard = find_leaf(key);
        const std::size_t slot = upper_bound_slot(*as_leaf<Key, Value>(guard.bytes()), key, comp_);
        return iterator{*this, std::move(guard), slot};
    }

    // A view over the keys in [lo, hi): one descent to lo (lower_bound), then the leaf chain
    // until a key is not less than hi. Works in a range-based for and with std::ranges
    // algorithms and views. Precondition: lo <= hi (lo == hi is the empty range).
    [[nodiscard]] range_type range(const Key& lo, const Key& hi) const {
        BPTREE_ASSERT(!comp_(hi, lo), "range(lo, hi) needs lo <= hi");
        return range_type{lower_bound(lo), sentinel{hi}};
    }

    // The batch interface: the tree calls f once per leaf with the keys and values of that
    // leaf that fall in [lo, hi), as two spans of equal length, in key order. One descent to
    // lo, then the leaf chain, with exactly one leaf guard alive at a time (moved to the next
    // leaf by move-assignment, like the iterator). f returns ScanStep::Stop to end the scan
    // early, ScanStep::Continue (or void) to go on. Leaves with nothing in range are skipped.
    //
    // Internal iteration: the tree owns the loop. The per-key work of the iterator (the
    // slot-equals-count check, the comparison with hi, the debug counter, building a pair)
    // happens once per leaf here, and f gets a tight loop over two arrays it can vectorise.
    //
    // LIFETIME: the spans point into the fixed leaf and are valid only during the call. A
    // span kept after f returns dangles (with a buffer pool it would read an evicted frame). f must
    // not modify the tree (debug builds assert it); collect the keys and modify afterwards.
    template <typename F>
        requires std::invocable<F&, std::span<const Key>, std::span<const Value>>
    // f is called once per leaf, so it is used as an lvalue and never forwarded (a forwarded
    // rvalue could be moved from by the first call).
    void scan(const Key& lo, const Key& hi,
              F&& f) const {  // NOLINT(cppcoreguidelines-missing-std-forward): see above
        BPTREE_ASSERT(!comp_(hi, lo), "scan(lo, hi, f) needs lo <= hi");
#ifndef NDEBUG
        const std::uint64_t modifications = modifications_;
#endif
        Guard guard = find_leaf(lo);
        std::size_t first = lower_bound_slot(*as_leaf<Key, Value>(guard.bytes()), lo, comp_);
        while (true) {
            const Leaf* leaf = as_leaf<Key, Value>(guard.bytes());
            const std::size_t count = leaf->header.count;
            // The whole rest of the leaf is in range unless its last key reaches hi: one
            // comparison per leaf, a binary search only on the last leaf of the scan.
            const bool ends_here = count > 0 && !comp_(leaf->keys.at(count - 1), hi);
            const std::size_t last = ends_here ? lower_bound_slot(*leaf, hi, comp_) : count;
            if (first < last) {
                const std::span<const Key> keys{leaf->keys.data() + first, last - first};
                const std::span<const Value> values{leaf->values.data() + first, last - first};
                const ScanStep step = call_scan_callback(f, keys, values);
#ifndef NDEBUG
                // Before the Stop check: a callback that modifies the tree and stops is still
                // a callback that modified the tree.
                BPTREE_ASSERT(modifications == modifications_, "scan() callback modified the tree");
#endif
                if (step == ScanStep::Stop) {
                    break;
                }
            }
            const PageId next = leaf->header.next_leaf;  // read before the guard moves on
            if (ends_here || !next.valid()) {
                break;
            }
            guard = store_->fix(next, Mode::Read);
            first = 0;
        }
    }

    // The key itself, or end(). Equal means neither is less (the comparator's equivalence),
    // not operator==, the same rule get() uses.
    [[nodiscard]] iterator find(const Key& key) const {
        iterator it = lower_bound(key);
        if (it == end() || comp_(key, it.key())) {
            return end();
        }
        return it;
    }

    // The tree's shape: node counts and fill per level, free pages, bytes per key (stats.hpp).
    // Walks the tree level by level with a queue of PageIds, one page fixed at a time (the
    // same rule as the path stack: IDs in the container, never guards), then the free list.
    // O(pages); fixes only in Read mode and leaves nothing pinned.
    [[nodiscard]] TreeStats stats() const {
        const MetaNode meta = read_meta();
        TreeStats s;
        s.height = meta.height;
        s.size = meta.size;
        s.page_size = PageSize;
        s.leaf_capacity = Leaf::kCapacity;
        s.inner_capacity = Inner::kCapacity;
        s.levels.assign(meta.height, LevelStats{});

        std::vector<PageId> level{meta.root};
        for (std::size_t l = meta.height; l-- > 0;) {
            LevelStats& out = s.levels.at(l);
            const auto capacity = static_cast<double>(l == 0 ? Leaf::kCapacity : Inner::kCapacity);
            out.min_fill = 1.0;
            std::vector<PageId> below;
            for (const PageId id : level) {
                const Guard guard = store_->fix(id, Mode::Read);
                std::size_t count = 0;
                if (l == 0) {
                    count = as_leaf<Key, Value>(guard.bytes())->header.count;
                } else {
                    const Inner* inner = as_inner<Key>(guard.bytes());
                    count = inner->header.count;
                    for (std::size_t i = 0; i <= count; ++i) {
                        below.push_back(inner->children.at(i));
                    }
                }
                ++out.nodes;
                out.entries += count;
                out.min_fill = std::min(out.min_fill, static_cast<double>(count) / capacity);
            }
            out.avg_fill =
                static_cast<double>(out.entries) / (static_cast<double>(out.nodes) * capacity);
            level = std::move(below);
        }

        for (PageId id = meta.free_list_head; id.valid(); ++s.free_pages) {
            const Guard guard = store_->fix(id, Mode::Read);
            id = as_free(guard.bytes())->next_free;
        }
        s.leaf_count = s.levels.front().nodes;
        for (std::size_t l = 1; l < s.levels.size(); ++l) {
            s.inner_count += s.levels.at(l).nodes;
        }
        const std::uint64_t pages = 1 + s.leaf_count + s.inner_count + s.free_pages;
        s.bytes_used = pages * PageSize;
        s.bytes_per_key =
            s.size == 0 ? 0.0 : static_cast<double>(s.bytes_used) / static_cast<double>(s.size);
        return s;
    }

    // Walks the whole tree and asserts every B+ tree invariant: sorted keys, separator
    // bounds, minimum fill (which depends on the merge policy), equal leaf depth (via levels),
    // the leaf chain, size and height, and that every page is reached exactly once. Then page
    // accounting: every page on the free list is a free page, none is also in the tree, and
    // (if the store can count its pages) meta + tree + free == all pages, so a page that was
    // dropped by mistake (a leak) is found. O(n), so tests call it, operations don't.
    //
    // Release builds: BPTREE_ASSERT is compiled out under NDEBUG, so this still walks the
    // pages but checks nothing. The walk only reads (Read guards), so it has no side effects.
    void validate() const {
        const MetaNode meta = read_meta();
        expect(meta.height >= 1 && meta.height <= kMaxHeight, meta_id_,
               "height must be in [1, kMaxHeight]");

        Walk walk;
        walk.policy = meta.merge_policy;
        walk.split = meta.split_policy;
        check(meta.root, meta.height - 1U, Bounds{}, /*is_root=*/true, walk);

        // Leaf chain: the leaves in key order, linked both ways, open at both ends.
        const std::size_t n = walk.leaves.size();
        for (std::size_t i = 0; i < n; ++i) {
            const LeafLinks& leaf = walk.leaves.at(i);
            const PageId expected_prev = i == 0 ? PageId::invalid() : walk.leaves.at(i - 1).id;
            const PageId expected_next = i + 1 == n ? PageId::invalid() : walk.leaves.at(i + 1).id;
            expect(leaf.prev == expected_prev, leaf.id, "prev_leaf is not the left neighbour");
            expect(leaf.next == expected_next, leaf.id, "next_leaf is not the right neighbour");
        }

        expect(walk.key_count == meta.size, meta_id_,
               "size in the meta page differs from the number of keys in the leaves");

        check_pages(meta, walk);
    }

    // Inserts only if the key is absent. Returns false (and changes no key or value) if it
    // exists. That path still fixes the leaf in Write mode, so today's store marks it dirty;
    // a buffer pool should set the dirty bit only when a guard was written through
    // (docs/design.md).
    bool insert(const Key& key, const Value& value) {
        return insert_impl(key, value, OnExisting::Keep);
    }

    // Upsert. Returns true if the key was newly inserted, false if an existing value was
    // overwritten (same convention as std::map::insert_or_assign).
    bool insert_or_assign(const Key& key, const Value& value) {
        return insert_impl(key, value, OnExisting::Overwrite);
    }

    // Removes the key. Returns false (and changes nothing, not even a dirty bit) if it is
    // absent, like std::map::erase(key) == 0.
    bool erase(const Key& key) {
        Path path;
        PageId leaf_id;
        std::size_t slot = 0;
        {
            // Read first: a miss must not fix the leaf in Write mode, because on disk a page
            // fixed for writing becomes dirty and is written back (and logged) for nothing.
            const Guard guard = find_leaf(key, &path, Mode::Read);
            trace_descent(path, guard.id(), key);
            const Leaf* leaf = as_leaf<Key, Value>(guard.bytes());
            slot = lower_bound_slot(*leaf, key, comp_);
            if (!key_at(*leaf, slot, key)) {
                return false;
            }
            leaf_id = guard.id();
        }
        // Single-threaded: nothing can change the leaf between the two fixes. With latches
        // (M10) this refix is where a concurrent writer could slip in.
        Guard leaf_guard = store_->fix(leaf_id, Mode::Write);
        Leaf* leaf = as_leaf<Key, Value>(leaf_guard.writable_bytes());
        remove_from_leaf(*leaf, slot);
        add_to_size(-1);
        note_modification();
        if constexpr (kTracing) {
            emit(TraceKind::LeafErase, leaf_id, PageId::invalid(), key);
        }

        // The parent's separator stays as it is, even if slot 0 was erased: a separator only
        // has to route (left keys < sep <= right keys still holds), it need not exist as a key.
        // The root leaf may shrink to 0 entries; every other leaf has a minimum.
        if (path.depth == 0) {
            return true;
        }
        if (merge_policy() == MergePolicy::Eager) {
            if (leaf->header.count < Leaf::kMinFill) {
                rebalance_upward(std::move(leaf_guard), path);
            }
        } else if (leaf->header.count == 0) {
            remove_empty_leaf(std::move(leaf_guard), path);
        }
        return true;
    }

   private:
    friend struct test::BTreeAccess;
    friend iterator;  // fixes leaves through store_
    using Guard = typename Store::Guard;

    // Debug builds fill a freed page with this byte, so a stale PageId that is read after a
    // merge shows nonsense keys (0xDBDB...) instead of plausible old ones.
    static constexpr std::byte kFreedPagePattern{0xDB};

    static constexpr std::size_t kMaxHeight = 32;

    // One step of the descent: an inner page and the child slot taken in it. Rebalancing
    // needs the slot to find the node's siblings and the separator between them.
    struct PathEntry {
        PageId page;
        std::size_t slot = 0;
    };

    struct Path {
        std::array<PathEntry, kMaxHeight> entries{};
        std::size_t depth = 0;

        void push(PageId page, std::size_t slot) {
            BPTREE_ASSERT(depth < kMaxHeight, "tree is higher than kMaxHeight");
            entries.at(depth) = PathEntry{page, slot};
            depth++;
        }

        [[nodiscard]] PathEntry pop() {
            BPTREE_ASSERT(depth > 0, "pop from an empty path");
            return entries.at(--depth);
        }
    };

    enum class OnExisting : std::uint8_t { Keep, Overwrite };

    BTree(Store& store, PageId meta_id, Compare comp, Observer observer) noexcept
        : store_{&store}, meta_id_{meta_id}, comp_{comp}, observer_{std::move(observer)} {}

    // ---- tracing (trace.hpp) ---------------------------------------------------------------

    // False for the default NoopObserver: every emit site is wrapped in `if constexpr
    // (kTracing)`, so without an observer not even the event's arguments are evaluated.
    static constexpr bool kTracing = !std::is_same_v<Observer, NoopObserver>;

    void emit(TraceKind kind, PageId page, PageId other = PageId::invalid(),
              std::optional<Key> key = std::nullopt) {
        observer_.on_event(TraceEvent<Key>{kind, page, other, std::move(key)});
    }

    // One Descend per page fixed on the way down: the inner pages of the path, then the leaf.
    // Emitted after find_leaf returns, so find_leaf stays const and lookups (get, lower_bound,
    // iterators) report nothing.
    void trace_descent(const Path& path, PageId leaf, const Key& key) {
        if constexpr (kTracing) {
            for (std::size_t i = 0; i < path.depth; ++i) {
                emit(TraceKind::Descend, path.entries.at(i).page, PageId::invalid(), key);
            }
            emit(TraceKind::Descend, leaf, PageId::invalid(), key);
        }
    }

    [[nodiscard]] Guard find_leaf(const Key& key, Path* path = nullptr,
                                  Mode leaf_mode = Mode::Read) const {
        const MetaNode meta = read_meta();
        BPTREE_ASSERT(meta.height >= 1, "tree height must be at least 1");
        BPTREE_ASSERT(meta.height <= kMaxHeight, "tree is higher than kMaxHeight");

        // Height convention: root level == height - 1, leaves are level 0.
        std::size_t level = meta.height - 1U;
        Guard guard = store_->fix(meta.root, level == 0 ? leaf_mode : Mode::Read);
        BPTREE_ASSERT(level_of(guard) == level, "root level does not match tree height");

        while (level > 0) {
            const Inner* inner = as_inner<Key>(guard.bytes());
            const std::size_t slot = child_slot(*inner, key, comp_);
            const PageId child = inner->children.at(slot);
            if (path != nullptr) {
                path->push(guard.id(), slot);
            }

            --level;
            // Fix the child first, then let the parent go (move-assign unfixes the parent).
            Guard child_guard = store_->fix(child, level == 0 ? leaf_mode : Mode::Read);
            BPTREE_ASSERT(level_of(child_guard) == level,
                          "child level must be exactly one below its parent");
            guard = std::move(child_guard);
        }
        return guard;
    }

    template <typename F>
    static ScanStep call_scan_callback(F& f, std::span<const Key> keys,
                                       std::span<const Value> values) {
        if constexpr (std::is_void_v<
                          std::invoke_result_t<F&, std::span<const Key>, std::span<const Value>>>) {
            std::invoke(f, keys, values);
            return ScanStep::Continue;
        } else {
            return std::invoke(f, keys, values);
        }
    }

    // The last leaf: down children[count] at every level (for -- on end()).
    [[nodiscard]] Guard rightmost_leaf() const {
        const MetaNode meta = read_meta();
        Guard guard = store_->fix(meta.root, Mode::Read);
        for (std::size_t level = meta.height - 1U; level > 0; --level) {
            const Inner* inner = as_inner<Key>(guard.bytes());
            const PageId child = inner->children.at(inner->header.count);
            guard = store_->fix(child, Mode::Read);
        }
        return guard;
    }

    [[nodiscard]] static std::size_t level_of(const Guard& guard) noexcept {
        return std::to_integer<std::size_t>(guard.bytes()[offsetof(PageHeader, level)]);
    }

    [[nodiscard]] bool key_at(const Leaf& leaf, std::size_t slot, const Key& key) const {
        return slot < leaf.header.count && !comp_(key, leaf.keys.at(slot));
    }

    struct LeafLinks {
        PageId id;
        PageId prev;
        PageId next;
    };

    struct Walk {
        MergePolicy policy = MergePolicy::Eager;  // decides the minimum fill
        SplitPolicy split = SplitPolicy::Half;    // RightmostAppend exempts the rightmost leaf
        std::set<PageId> visited;

        std::vector<LeafLinks> leaves;

        std::uint64_t key_count = 0;
    };

    struct Bounds {
        std::optional<Key> lo;
        std::optional<Key> hi;
    };

    // Checks the subtree at `id`, which must sit at `level` and stay inside `bounds`.
    // Recursion depth is the tree height (<= kMaxHeight), so recursion is safe.
    void check(PageId id, std::size_t level, const Bounds& bounds, bool is_root, Walk& walk) const {
        const bool first_visit = walk.visited.insert(id).second;
        expect(first_visit, id, "page reached twice: two parents point at one child");

        const Guard guard = store_->fix(id, Mode::Read);
        const PageType type = detail::page_type_of<PageSize>(guard.bytes());
        expect(level_of(guard) == level, id, "level is not exactly one below the parent's");
        expect(type == (level == 0 ? PageType::Leaf : PageType::Inner), id,
               "type byte does not match the level (0 = leaf, above 0 = inner)");

        if (level == 0) {
            const Leaf* leaf = as_leaf<Key, Value>(guard.bytes());
            check_keys(id, leaf->keys, leaf->header.count, bounds);
            // An uneven split leaves the new rightmost leaf with as little as one entry, so
            // under RightmostAppend the rightmost leaf may be underfull, like the root: it
            // needs only one entry (erase rebalances it like any leaf below kMinFill, which
            // evens it out with its left sibling). Every other leaf keeps the usual minimum.
            const bool rightmost = !leaf->header.next_leaf.valid();
            if (walk.split == SplitPolicy::RightmostAppend && rightmost && !is_root) {
                expect(leaf->header.count >= 1, id, "node is below its minimum fill");
            } else {
                check_fill<Leaf>(id, leaf->header.count, is_root, walk.policy);
            }
            walk.leaves.push_back({id, leaf->header.prev_leaf, leaf->header.next_leaf});
            walk.key_count += leaf->header.count;
            return;
        }

        const Inner* inner = as_inner<Key>(guard.bytes());
        const std::size_t count = inner->header.count;
        check_keys(id, inner->keys, count, bounds);
        check_fill<Inner>(id, count, is_root, walk.policy);

        // Child i holds [sep[i-1], sep[i]); the outer children inherit the parent's bounds.
        for (std::size_t i = 0; i <= count; ++i) {
            const Bounds child{i == 0 ? bounds.lo : std::optional<Key>{inner->keys.at(i - 1)},
                               i == count ? bounds.hi : std::optional<Key>{inner->keys.at(i)}};
            check(inner->children.at(i), level - 1, child, /*is_root=*/false, walk);
        }
    }

    // Keys in [0, count) strictly increasing under comp_, and every key inside `bounds`.
    template <std::size_t N>
    void check_keys(PageId id, const std::array<Key, N>& keys, std::size_t count,
                    const Bounds& bounds) const {
        expect(count <= N, id, "count exceeds capacity");
        for (std::size_t i = 0; i < count && i < N; ++i) {
            const Key& k = keys.at(i);
            if (i > 0) {
                expect(comp_(keys.at(i - 1), k), id, "keys are not strictly increasing");
            }
            expect(!bounds.lo || !comp_(k, *bounds.lo), id, "key below its subtree's lower bound");
            expect(!bounds.hi || comp_(k, *bounds.hi), id,
                   "key not below its subtree's upper bound");
        }
    }

    // Free list and page accounting (see validate()).
    void check_pages(const MetaNode& meta, const Walk& walk) const {
        expect(!walk.visited.contains(meta_id_), meta_id_, "the meta page is reached as a node");
        std::set<PageId> free_pages;
        for (PageId id = meta.free_list_head; id.valid();) {
            // A cycle comes back to a page already seen; so does a page linked twice.
            expect(free_pages.insert(id).second, id, "free list has a cycle");
            expect(!walk.visited.contains(id), id, "page is both in the tree and on the free list");
            const Guard guard = store_->fix(id, Mode::Read);
            id = as_free(guard.bytes())->next_free;  // asserts the type byte is Free
        }
        if constexpr (requires(const Store& s) { s.allocated_page_count(); }) {
            const std::size_t accounted = 1 + walk.visited.size() + free_pages.size();
            expect(accounted == store_->allocated_page_count(), meta_id_,
                   "page leak: meta + tree + free list != pages allocated in the store");
        }
    }

    // The smallest count a node may have. The root is exempt from the usual minimum
    // (Node::kMinRootFill). Under OnlyWhenEmpty a non-root node only has to be non-empty:
    // a leaf at least 1 entry, an inner node at least 1 child, which is 0 keys.
    template <typename Node>
    [[nodiscard]] static std::size_t min_fill(bool is_root, MergePolicy policy) noexcept {
        if (is_root) {
            return Node::kMinRootFill;
        }
        if (policy == MergePolicy::Eager) {
            return Node::kMinFill;
        }
        return std::is_same_v<Node, Leaf> ? 1 : 0;
    }

    template <typename Node>
    static void check_fill(PageId id, std::size_t count, bool is_root,
                           MergePolicy policy) noexcept {
        expect(count <= Node::kCapacity, id, "count exceeds capacity");
        expect(count >= min_fill<Node>(is_root, policy), id, "node is below its minimum fill");
    }

    // BPTREE_ASSERT plus the page number, so a failure says WHICH page broke WHICH invariant.
    static void expect(bool ok, [[maybe_unused]] PageId id,
                       [[maybe_unused]] const char* what) noexcept {
#ifndef NDEBUG
        if (!ok) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): same reason as assert_fail
            std::fprintf(stderr, "validate(): page %" PRIu64 ": %s\n", id.page_number(), what);
        }
#endif
        BPTREE_ASSERT(ok, what);
    }

    // Shared by insert and insert_or_assign, so the two can never drift apart.
    bool insert_impl(const Key& key, const Value& value, OnExisting on_existing) {
        Path path;
        std::optional<Split> split;
        {
            Guard guard = find_leaf(key, &path, Mode::Write);
            trace_descent(path, guard.id(), key);
            Leaf* leaf = as_leaf<Key, Value>(guard.writable_bytes());

            const std::size_t slot = lower_bound_slot(*leaf, key, comp_);
            if (key_at(*leaf, slot, key)) {
                if (on_existing == OnExisting::Overwrite) {
                    leaf->values.at(slot) = value;
                    note_modification();
                    if constexpr (kTracing) {
                        emit(TraceKind::LeafUpdate, guard.id(), PageId::invalid(), key);
                    }
                }
                return false;
            }

            // The size changes together with the leaf, before any split travels up, so every
            // trace event after this one sees a meta page that counts the new key.
            if (leaf->header.count < Leaf::kCapacity) {
                insert_into_leaf(*leaf, slot, key, value);
                add_to_size(1);
                if constexpr (kTracing) {
                    emit(TraceKind::LeafInsert, guard.id(), PageId::invalid(), key);
                }
            } else {
                split = split_leaf(guard, slot, key, value);
                add_to_size(1);
                if constexpr (kTracing) {
                    emit(TraceKind::LeafSplit, split->left, split->right, split->separator);
                }
            }
        }  // the leaf is unfixed here; the parent is fixed on its own below

        if (split.has_value()) {
            insert_into_parent(path, *split);
        }
        note_modification();
        return true;
    }

    // Room in the leaf: shift [slot, count) one place right and write the pair at slot.
    static void insert_into_leaf(Leaf& leaf, std::size_t slot, const Key& key, const Value& value) {
        const std::size_t count = leaf.header.count;
        BPTREE_ASSERT(count < Leaf::kCapacity, "insert_into_leaf on a full leaf");
        // The ranges overlap, so copy from the back.
        const auto first = static_cast<std::ptrdiff_t>(slot);
        const auto last = static_cast<std::ptrdiff_t>(count);
        std::copy_backward(leaf.keys.begin() + first, leaf.keys.begin() + last,
                           leaf.keys.begin() + last + 1);
        std::copy_backward(leaf.values.begin() + first, leaf.values.begin() + last,
                           leaf.values.begin() + last + 1);
        leaf.keys.at(slot) = key;
        leaf.values.at(slot) = value;
        leaf.header.count = static_cast<std::uint16_t>(count + 1);
    }

    // Removes the entry at slot: [slot + 1, count) moves one place left. The ranges overlap
    // and the copy goes left, so it copies from the front (the mirror of insert_into_leaf).
    static void remove_from_leaf(Leaf& leaf, std::size_t slot) {
        const std::size_t count = leaf.header.count;
        BPTREE_ASSERT(slot < count, "remove_from_leaf past the last entry");
        const auto first = static_cast<std::ptrdiff_t>(slot);
        const auto last = static_cast<std::ptrdiff_t>(count);
        std::copy(leaf.keys.begin() + first + 1, leaf.keys.begin() + last,
                  leaf.keys.begin() + first);
        std::copy(leaf.values.begin() + first + 1, leaf.values.begin() + last,
                  leaf.values.begin() + first);
        leaf.header.count = static_cast<std::uint16_t>(count - 1);
    }

    // ---- rebalancing after erase ---------------------------------------------------------

    // Typed view of a fixed page, for code that works on leaves and inner nodes alike.
    template <typename Node>
    [[nodiscard]] static Node* node_of(Guard& guard) {
        if constexpr (std::is_same_v<Node, Leaf>) {
            return as_leaf<Key, Value>(guard.writable_bytes());
        } else {
            return as_inner<Key>(guard.writable_bytes());
        }
    }

    // A node's count, read through a short Read fix. Used to ask a sibling whether it can
    // lend before fixing it for writing: a sibling that is only looked at stays clean.
    template <typename Node>
    [[nodiscard]] std::size_t count_of(PageId id) const {
        const Guard guard = store_->fix(id, Mode::Read);
        if constexpr (std::is_same_v<Node, Leaf>) {
            return as_leaf<Key, Value>(guard.bytes())->header.count;
        } else {
            return as_inner<Key>(guard.bytes())->header.count;
        }
    }

    // A non-root leaf fell below kMinFill. Fixes it with a sibling under the same parent;
    // as long as that fix is a merge, the parent lost a separator and may underflow in turn,
    // so the loop walks up the path stack (the mirror of insert_into_parent): an inner node
    // that underflows is fixed the same way, one level up. It stops at the first node that
    // is still at or above its minimum, at the first redistribution (which never changes the
    // parent's count), or at the root, which collapses once it has no separator left.
    void rebalance_upward(Guard leaf_guard, Path& path) {
        PathEntry up = path.pop();
        Guard parent_guard = store_->fix(up.page, Mode::Write);
        bool merged =
            rebalance<Leaf>(std::move(leaf_guard), *node_of<Inner>(parent_guard), up.slot);
        while (merged) {
            const Inner* parent = node_of<Inner>(parent_guard);
            if (path.depth == 0) {
                // The root is exempt from the minimum; it only goes with its last separator.
                if (parent->header.count == 0) {
                    collapse_root(std::move(parent_guard));
                }
                return;
            }
            if (parent->header.count >= Inner::kMinFill) {
                return;
            }
            // The parent underflowed: it is the node to fix, one level up.
            Guard node_guard = std::move(parent_guard);
            up = path.pop();
            parent_guard = store_->fix(up.page, Mode::Write);
            merged =
                rebalance<Inner>(std::move(node_guard), *node_of<Inner>(parent_guard), up.slot);
        }
    }

    // Root collapse, the mirror of grow_root: the root is an inner node that lost its last
    // separator, so it routes everything to its single child. That child becomes the root
    // and the old root page is freed. One level disappears from every path at once, so all
    // leaves stay at the same depth: this is the only place where the tree gets shorter.
    //
    // Under OnlyWhenEmpty the child may itself be an inner node with 0 keys (one child); it
    // then collapses too, so this loops. Under Eager the child of a collapsing root always
    // has separators, so the loop runs once.
    void collapse_root(Guard&& root_guard) {
        Guard root = std::move(root_guard);
        while (true) {
            const Inner* node = as_inner<Key>(root.bytes());
            BPTREE_ASSERT(node->header.count == 0, "collapse of a root that still has separators");
            const PageId child = node->children.at(0);
            {
                Guard meta_guard = store_->fix(meta_id_, Mode::Write);
                MetaNode* meta = as_meta(meta_guard.writable_bytes());
                BPTREE_ASSERT(meta->root == root.id(),
                              "collapse_root on a page that is not the root");
                BPTREE_ASSERT(meta->height >= 2, "a leaf root cannot collapse");
                meta->root = child;
                meta->height -= 1;  // the child sat at level height - 2 == new height - 1
            }  // release the meta page first: free_node fixes it again (free list head)
            if constexpr (kTracing) {
                emit(TraceKind::RootCollapse, root.id(), child);
            }
            free_node(std::move(root));
            if (!is_inner_without_keys(child)) {
                return;
            }
            root = store_->fix(child, Mode::Write);
        }
    }

    [[nodiscard]] bool is_inner_without_keys(PageId id) const {
        const Guard guard = store_->fix(id, Mode::Read);
        return level_of(guard) > 0 && as_inner<Key>(guard.bytes())->header.count == 0;
    }

    // OnlyWhenEmpty: a non-root leaf lost its last entry, so it leaves the tree. It is
    // unlinked from the leaf chain (prev and next may be cousins under other parents; that
    // is fine, the chain is linked by PageId), freed, and removed from its parent together
    // with one neighbouring separator (remove_child). That is always correct: the removed
    // child held no keys, and the neighbour's key range simply widens to cover its range.
    //
    // A non-root inner node may shrink to 0 keys and 1 child, which still routes correctly.
    // When it loses that last child it is empty and is removed from its own parent the same
    // way, so this can cascade up the path stack. The root collapse rule is unchanged.
    void remove_empty_leaf(Guard leaf_guard, Path& path) {
        {
            const Leaf* leaf = node_of<Leaf>(leaf_guard);
            BPTREE_ASSERT(leaf->header.count == 0, "remove_empty_leaf on a leaf with entries");
            const PageId prev = leaf->header.prev_leaf;
            const PageId next = leaf->header.next_leaf;
            if (prev.valid()) {
                Guard prev_guard = store_->fix(prev, Mode::Write);
                node_of<Leaf>(prev_guard)->header.next_leaf = next;
            }
            if (next.valid()) {
                Guard next_guard = store_->fix(next, Mode::Write);
                node_of<Leaf>(next_guard)->header.prev_leaf = prev;
            }
        }
        PageId removed = leaf_guard.id();
        if constexpr (kTracing) {
            // No real merge: the parent drops the empty leaf (see trace.hpp).
            emit(TraceKind::MergeLeaves, path.entries.at(path.depth - 1).page, removed);
        }
        free_node(std::move(leaf_guard));

        while (true) {
            const PathEntry up = path.pop();
            Guard parent_guard = store_->fix(up.page, Mode::Write);
            auto* parent = node_of<Inner>(parent_guard);
            BPTREE_ASSERT(parent->children.at(up.slot) == removed,
                          "path stack does not lead back to the removed node");
            if (parent->header.count == 0) {
                // The removed node was its only child: the parent is empty and goes too.
                // Never the root: a root with 0 keys has already collapsed.
                BPTREE_ASSERT(path.depth > 0, "the root has at least one separator");
                removed = parent_guard.id();
                if constexpr (kTracing) {
                    emit(TraceKind::MergeInner, path.entries.at(path.depth - 1).page, removed);
                }
                free_node(std::move(parent_guard));
                continue;
            }
            remove_child(*parent, up.slot);
            if (path.depth == 0 && parent->header.count == 0) {
                collapse_root(std::move(parent_guard));
            }
            return;
        }
    }

    // Fixes the underflowing node at parent.children[slot] with one of its siblings.
    //
    // Conventions (the same for leaves and inner nodes):
    //  - Siblings come from the parent only, never from the leaf chain: next_leaf may be a
    //    cousin under another parent, and two parents would have to change at once.
    //  - Left first: borrow from the left sibling if it has more than the minimum, else
    //    from the right one. If neither can lend, merge with the left one; only the leftmost
    //    child merges with its right sibling.
    //  - The pair is then renamed (left, right) with the separator index s between them
    //    (s = slot - 1 with the left sibling, s = slot with the right one), so the code below
    //    does not care which of the two underflowed. A merge always keeps the left page.
    //
    // Returns true if it merged: the parent then has one separator and one child less.
    template <typename Node>
    bool rebalance(Guard node_guard, Inner& parent, std::size_t slot) {
        const std::size_t count = parent.header.count;
        BPTREE_ASSERT(parent.children.at(slot) == node_guard.id(),
                      "path stack does not lead back to the underflowing node");
        BPTREE_ASSERT(count >= 1, "a parent with one child leaves no sibling to rebalance with");

        const std::size_t own = node_of<Node>(node_guard)->header.count;
        if (slot > 0 && can_lend<Node>(count_of<Node>(parent.children.at(slot - 1)), own)) {
            Guard left = store_->fix(parent.children.at(slot - 1), Mode::Write);
            redistribute(*node_of<Node>(left), *node_of<Node>(node_guard),
                         parent.keys.at(slot - 1));
            if constexpr (kTracing) {
                emit(TraceKind::BorrowFromLeft, node_guard.id(), left.id(),
                     parent.keys.at(slot - 1));
            }
            return false;
        }
        if (slot < count && can_lend<Node>(count_of<Node>(parent.children.at(slot + 1)), own)) {
            Guard right = store_->fix(parent.children.at(slot + 1), Mode::Write);
            redistribute(*node_of<Node>(node_guard), *node_of<Node>(right), parent.keys.at(slot));
            if constexpr (kTracing) {
                emit(TraceKind::BorrowFromRight, node_guard.id(), right.id(), parent.keys.at(slot));
            }
            return false;
        }
        // Neither sibling can lend, so the pair holds fewer than 2 * kMinFill entries (usually
        // kMinFill - 1 + kMinFill): it fits in one page (see kMinFill in node.hpp).
        if (slot > 0) {
            Guard left = store_->fix(parent.children.at(slot - 1), Mode::Write);
            merge<Node>(left, std::move(node_guard), parent, slot - 1);
        } else {
            Guard right = store_->fix(parent.children.at(slot + 1), Mode::Write);
            merge<Node>(node_guard, std::move(right), parent, slot);
        }
        return true;
    }

    // A sibling with `sibling` entries can lend to a node with `own` if it is above the minimum
    // and the two together still fill both halves of an even redistribution to the minimum.
    // In the textbook case (own == kMinFill - 1) the second test follows from the first. It
    // matters for the rightmost leaf under SplitPolicy::RightmostAppend, which may hold fewer:
    // evening out 4 + 0 entries would leave 2 + 2, below the minimum on both sides, so such a
    // pair merges instead (it fits, since it holds fewer than 2 * kMinFill).
    template <typename Node>
    [[nodiscard]] static bool can_lend(std::size_t sibling, std::size_t own) noexcept {
        return sibling > Node::kMinFill && sibling + own >= 2 * Node::kMinFill;
    }

    // Moves everything of `right` into `left`, removes separator s and child s + 1 (the right
    // page) from the parent and frees the right page. The left page keeps its PageId and its
    // place in the leaf chain, so only the link around the right page has to change.
    template <typename Node>
    void merge(Guard& left_guard, Guard&& right_guard, Inner& parent, std::size_t s) {
        Guard right_page = std::move(right_guard);
        Node* left = node_of<Node>(left_guard);
        const Node* right = node_of<Node>(right_page);
        const Key separator = parent.keys.at(s);  // remove_child shifts it away below
        append(*left, *right, separator);
        if constexpr (std::is_same_v<Node, Leaf>) {
            // Leaf chain, the mirror of split_leaf: left -> right -> next becomes left -> next.
            // Three pages, two links.
            left->header.next_leaf = right->header.next_leaf;
            if (right->header.next_leaf.valid()) {
                Guard next_guard = store_->fix(right->header.next_leaf, Mode::Write);
                as_leaf<Key, Value>(next_guard.writable_bytes())->header.prev_leaf =
                    left_guard.id();
            }
        }
        remove_child(parent, s + 1);
        if constexpr (kTracing) {
            constexpr TraceKind kind =
                std::is_same_v<Node, Leaf> ? TraceKind::MergeLeaves : TraceKind::MergeInner;
            emit(kind, left_guard.id(), right_page.id(), separator);
        }
        free_node(std::move(right_page));  // `right` dangles from here on
    }

    // Leaf merge: right's entries go behind left's. The separator between them is DROPPED:
    // it only routed between two pages that are now one, and the data lives in the leaves.
    // (An inner merge pulls it down instead, see the Inner overload below.)
    static void append(Leaf& left, const Leaf& right, const Key& /*separator*/) {
        const std::size_t l = left.header.count;
        const std::size_t r = right.header.count;
        BPTREE_ASSERT(l + r <= Leaf::kCapacity, "merged leaf would overflow");
        const auto at = static_cast<std::ptrdiff_t>(l);
        const auto n = static_cast<std::ptrdiff_t>(r);
        std::copy(right.keys.begin(), right.keys.begin() + n, left.keys.begin() + at);
        std::copy(right.values.begin(), right.values.begin() + n, left.values.begin() + at);
        left.header.count = static_cast<std::uint16_t>(l + r);
    }

    // Inner merge: left's keys, then the separator PULLED DOWN from the parent, then right's
    // keys; right's children go behind left's. The separator is exactly the key that has to
    // sit between left's last child and right's first child (the mirror of move up in
    // split_inner). Fits: (kMinFill - 1) + 1 + kMinFill <= kCapacity.
    static void append(Inner& left, const Inner& right, const Key& separator) {
        const std::size_t l = left.header.count;
        const std::size_t r = right.header.count;
        BPTREE_ASSERT(l + 1 + r <= Inner::kCapacity, "merged inner node would overflow");
        const auto at = static_cast<std::ptrdiff_t>(l);
        const auto n = static_cast<std::ptrdiff_t>(r);
        left.keys.at(l) = separator;
        std::copy(right.keys.begin(), right.keys.begin() + n, left.keys.begin() + at + 1);
        std::copy(right.children.begin(), right.children.begin() + n + 1,
                  left.children.begin() + at + 1);
        left.header.count = static_cast<std::uint16_t>(l + 1 + r);
    }

    // Evens out two sibling inner nodes. The separator ROTATES through the parent: it is the
    // only key that says where left's subtree ends, so it can't stay put while children move
    // across. Overflow buffer, as in split_inner:
    //   keys     = left's keys, separator, right's keys        (total keys)
    //   children = left's children, right's children           (total + 1)
    // With m = total / 2: left gets keys [0, m) and children [0, m], key m moves up into the
    // parent, right gets keys (m, total) and children [m + 1, total].
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): (left, right) in key order, always
    static void redistribute(Inner& left, Inner& right, Key& separator) {
        constexpr std::size_t kMax = 2 * Inner::kCapacity + 1;
        std::array<Key, kMax> keys{};
        std::array<PageId, kMax + 1> children{};
        const auto l = static_cast<std::ptrdiff_t>(left.header.count);
        const auto r = static_cast<std::ptrdiff_t>(right.header.count);
        std::copy(left.keys.begin(), left.keys.begin() + l, keys.begin());
        keys.at(static_cast<std::size_t>(l)) = separator;
        std::copy(right.keys.begin(), right.keys.begin() + r, keys.begin() + l + 1);
        std::copy(left.children.begin(), left.children.begin() + l + 1, children.begin());
        std::copy(right.children.begin(), right.children.begin() + r + 1, children.begin() + l + 1);

        const std::ptrdiff_t total = l + 1 + r;
        const std::ptrdiff_t m = total / 2;
        std::copy(keys.begin(), keys.begin() + m, left.keys.begin());
        std::copy(children.begin(), children.begin() + m + 1, left.children.begin());
        separator = keys.at(static_cast<std::size_t>(m));
        std::copy(keys.begin() + m + 1, keys.begin() + total, right.keys.begin());
        std::copy(children.begin() + m + 1, children.begin() + total + 1, right.children.begin());
        left.header.count = static_cast<std::uint16_t>(m);
        right.header.count = static_cast<std::uint16_t>(total - m - 1);
    }

    // Removes child i and the separator next to it: keys[i - 1] (the one to its left) when
    // i > 0, keys[0] when i == 0. The neighbouring child's key range widens to cover the
    // removed one. Keys and children both shift one place left.
    static void remove_child(Inner& node, std::size_t i) {
        const std::size_t count = node.header.count;
        BPTREE_ASSERT(count >= 1 && i <= count, "remove_child out of range");
        const auto key_slot = static_cast<std::ptrdiff_t>(i > 0 ? i - 1 : 0);
        const auto child = static_cast<std::ptrdiff_t>(i);
        const auto last = static_cast<std::ptrdiff_t>(count);
        std::copy(node.keys.begin() + key_slot + 1, node.keys.begin() + last,
                  node.keys.begin() + key_slot);
        std::copy(node.children.begin() + child + 1, node.children.begin() + last + 1,
                  node.children.begin() + child);
        node.header.count = static_cast<std::uint16_t>(count - 1);
    }

    // Evens out two sibling leaves and writes the new separator between them.
    //
    // Method: the overflow buffer from split_leaf, in reverse. Both leaves' entries go, in
    // order, into one buffer of 2 * kCapacity; [0, m) goes back into left and [m, total)
    // into right. Moving as many entries as needed to even out (instead of borrowing exactly
    // one) leaves both leaves above the minimum, so the next erase does not underflow again.
    // The leaf chain does not change: both pages stay where they are.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): (left, right) in key order, always
    static void redistribute(Leaf& left, Leaf& right, Key& separator) {
        constexpr std::size_t kMax = 2 * Leaf::kCapacity;
        std::array<Key, kMax> keys{};
        std::array<Value, kMax> values{};
        const auto l = static_cast<std::ptrdiff_t>(left.header.count);
        const auto r = static_cast<std::ptrdiff_t>(right.header.count);
        std::copy(left.keys.begin(), left.keys.begin() + l, keys.begin());
        std::copy(left.values.begin(), left.values.begin() + l, values.begin());
        std::copy(right.keys.begin(), right.keys.begin() + r, keys.begin() + l);
        std::copy(right.values.begin(), right.values.begin() + r, values.begin() + l);

        const std::ptrdiff_t total = l + r;
        const std::ptrdiff_t m = total / 2;
        std::copy(keys.begin(), keys.begin() + m, left.keys.begin());
        std::copy(values.begin(), values.begin() + m, left.values.begin());
        std::copy(keys.begin() + m, keys.begin() + total, right.keys.begin());
        std::copy(values.begin() + m, values.begin() + total, right.values.begin());
        left.header.count = static_cast<std::uint16_t>(m);
        right.header.count = static_cast<std::uint16_t>(total - m);

        // The same rule as copy up in split_leaf: redistribution is a split of the combined
        // entries, so the separator is the first key of the right half.
        separator = right.keys.at(0);
    }

    // Entries the left leaf keeps in an uneven rightmost split: kRightmostSplitFillPercent of
    // the kCapacity + 1 entries, at least half (tiny test pages) and at most kCapacity (the
    // right leaf always gets the new key).
    static constexpr std::size_t kRightmostLeftCount =
        std::clamp<std::size_t>((Leaf::kCapacity + 1) * kRightmostSplitFillPercent / 100,
                                (Leaf::kCapacity + 2) / 2, Leaf::kCapacity);

    // The result of a split: the parent must route keys >= separator to `right`.
    struct Split {
        Key separator;
        PageId left;
        PageId right;
    };

    // Splits a full leaf while inserting (key, value) at `slot`.
    //
    // Method: an overflow buffer. All kCapacity + 1 entries (the old ones plus the new one)
    // are first copied, in order, into two local arrays; then [0, m) goes back into the left
    // leaf and [m, kCapacity + 1) into a new right leaf. That costs one extra copy (about one
    // page on the stack), but it has a single code path. Splitting in place saves the copy
    // but needs four cases (new key left or right of m, in each half); try it later with the
    // property tests as a safety net.
    Split split_leaf(Guard& left_guard, std::size_t slot, const Key& key, const Value& value) {
        Leaf* left = as_leaf<Key, Value>(left_guard.writable_bytes());
        BPTREE_ASSERT(left->header.count == Leaf::kCapacity, "split_leaf on a leaf with room");

        constexpr std::size_t kTotal = Leaf::kCapacity + 1;
        // The left half gets the extra one. Under RightmostAppend an append to the rightmost
        // leaf (no next leaf, the new key past the last slot) keeps 90% on the left instead:
        // ascending keys never come back to the left leaf, so it stays that full.
        const bool append = !left->header.next_leaf.valid() && slot == Leaf::kCapacity &&
                            read_meta().split_policy == SplitPolicy::RightmostAppend;
        const std::size_t left_count = append ? kRightmostLeftCount : (kTotal + 1) / 2;
        std::array<Key, kTotal> keys{};
        std::array<Value, kTotal> values{};

        // Overflow buffer = old [0, slot), the new pair, old [slot, kCapacity).
        const auto at = static_cast<std::ptrdiff_t>(slot);
        std::copy(left->keys.begin(), left->keys.begin() + at, keys.begin());
        std::copy(left->keys.begin() + at, left->keys.end(), keys.begin() + at + 1);
        std::copy(left->values.begin(), left->values.begin() + at, values.begin());
        std::copy(left->values.begin() + at, left->values.end(), values.begin() + at + 1);
        keys.at(slot) = key;
        values.at(slot) = value;

        // The new right leaf comes from allocate_node(), already fixed in Write mode.
        Guard right_guard = allocate_node();
        Leaf* right = format_leaf<Key, Value>(right_guard.writable_bytes());

        const auto mid = static_cast<std::ptrdiff_t>(left_count);
        std::copy(keys.begin(), keys.begin() + mid, left->keys.begin());
        std::copy(values.begin(), values.begin() + mid, left->values.begin());
        std::copy(keys.begin() + mid, keys.end(), right->keys.begin());
        std::copy(values.begin() + mid, values.end(), right->values.begin());
        left->header.count = static_cast<std::uint16_t>(left_count);
        right->header.count = static_cast<std::uint16_t>(kTotal - left_count);
        // Slots [left_count, kCapacity) of the left leaf keep stale entries. Nothing reads
        // past count, and validate() checks only [0, count).

        // Leaf chain: four links on three pages, the right leaf's own links first.
        const PageId left_id = left_guard.id();
        const PageId right_id = right_guard.id();
        right->header.next_leaf = left->header.next_leaf;
        right->header.prev_leaf = left_id;
        if (right->header.next_leaf.valid()) {
            Guard next_guard = store_->fix(right->header.next_leaf, Mode::Write);
            as_leaf<Key, Value>(next_guard.writable_bytes())->header.prev_leaf = right_id;
        }
        left->header.next_leaf = right_id;

        // Copy up: the separator is the right leaf's first key, and it STAYS in the leaf,
        // because leaves hold all data. It satisfies left keys < sep <= right keys.
        return Split{right->keys.at(0), left_id, right_id};
    }

    // Hooks the new right node into the tree. Walks back up the path stack with a pending
    // (separator, right) pair: a parent with room takes it and we stop; a full parent splits
    // and hands a new pair one level up; past the root, the tree grows a new root.
    void insert_into_parent(Path& path, Split split) {
        while (path.depth > 0) {
            // The slot recorded on the way down is where split.left hangs: separators do not
            // change during the descent, so this equals child_slot(*parent, split.separator).
            const auto [parent_id, slot] = path.pop();

            Guard parent_guard = store_->fix(parent_id, Mode::Write);
            Inner* parent = as_inner<Key>(parent_guard.writable_bytes());

            BPTREE_ASSERT(parent->children.at(slot) == split.left,
                          "path stack does not lead back to the split node");

            if (parent->header.count < Inner::kCapacity) {
                insert_into_inner(*parent, slot, split);
                return;
            }
            split = split_inner(parent_guard, slot, split);
            if constexpr (kTracing) {
                emit(TraceKind::InnerSplit, split.left, split.right, split.separator);
            }
        }
        grow_root(split);  // the root itself split
    }

    // Room in the inner node: keys shift from slot, children from slot + 1. The old left
    // child keeps its place; the new right child goes immediately right of the new separator.
    static void insert_into_inner(Inner& node, std::size_t slot, const Split& split) {
        const std::size_t count = node.header.count;
        BPTREE_ASSERT(count < Inner::kCapacity, "insert_into_inner on a full node");
        const auto first = static_cast<std::ptrdiff_t>(slot);
        const auto last = static_cast<std::ptrdiff_t>(count);
        std::copy_backward(node.keys.begin() + first, node.keys.begin() + last,
                           node.keys.begin() + last + 1);
        std::copy_backward(node.children.begin() + first + 1, node.children.begin() + last + 1,
                           node.children.begin() + last + 2);
        node.keys.at(slot) = split.separator;
        node.children.at(slot + 1) = split.right;
        node.header.count = static_cast<std::uint16_t>(count + 1);
    }

    // Splits a full inner node while inserting the pending pair at `slot`. Overflow buffer,
    // as in split_leaf: kCapacity + 1 keys and kCapacity + 2 children, in order. Then
    //   left  keeps keys [0, m)              and children [0, m]
    //   key m MOVES up (it leaves both halves: inner keys only route)
    //   right gets  keys (m, kCapacity]      and children [m + 1, kCapacity + 1]
    Split split_inner(Guard& left_guard, std::size_t slot, const Split& pending) {
        Inner* left = as_inner<Key>(left_guard.writable_bytes());
        BPTREE_ASSERT(left->header.count == Inner::kCapacity, "split_inner on a node with room");

        constexpr std::size_t kTotalKeys = Inner::kCapacity + 1;
        constexpr std::size_t kMid = kTotalKeys / 2;  // = (kCapacity + 1) / 2
        std::array<Key, kTotalKeys> keys{};
        std::array<PageId, kTotalKeys + 1> children{};

        // keys     = old [0, slot), separator, old [slot, kCapacity)
        // children = old [0, slot],  right,     old [slot + 1, kCapacity + 1)
        const auto at = static_cast<std::ptrdiff_t>(slot);
        std::copy(left->keys.begin(), left->keys.begin() + at, keys.begin());
        std::copy(left->keys.begin() + at, left->keys.end(), keys.begin() + at + 1);
        std::copy(left->children.begin(), left->children.begin() + at + 1, children.begin());
        std::copy(left->children.begin() + at + 1, left->children.end(), children.begin() + at + 2);
        keys.at(slot) = pending.separator;
        children.at(slot + 1) = pending.right;

        // Same level as the node that split. Inner nodes have no sibling links to fix.
        Guard right_guard = allocate_node();
        Inner* right = format_inner<Key>(right_guard.writable_bytes(), left->header.level);

        constexpr auto kM = static_cast<std::ptrdiff_t>(kMid);
        std::copy(keys.begin(), keys.begin() + kM, left->keys.begin());
        std::copy(children.begin(), children.begin() + kM + 1, left->children.begin());
        std::copy(keys.begin() + kM + 1, keys.end(), right->keys.begin());
        std::copy(children.begin() + kM + 1, children.end(), right->children.begin());
        left->header.count = static_cast<std::uint16_t>(kMid);
        right->header.count = static_cast<std::uint16_t>(kTotalKeys - kMid - 1);

        return Split{keys.at(kMid), left_guard.id(), right_guard.id()};
    }

    // Root split: a new root above the old one. The tree only ever grows here, which adds
    // one level to every path at once, so all leaves stay at the same depth.
    //
    // allocate_node() fixes the meta page itself (free list head), so the meta guard here is
    // only taken after it returns: one page is never fixed twice at the same time.
    void grow_root(const Split& split) {
        const std::uint32_t height = read_meta().height;
        BPTREE_ASSERT(height < kMaxHeight, "tree would grow past kMaxHeight");

        Guard root_guard = allocate_node();
        // The old root is at level height - 1, so the new one is at level height.
        Inner* root =
            format_inner<Key>(root_guard.writable_bytes(), static_cast<std::uint8_t>(height));
        root->keys.at(0) = split.separator;
        root->children.at(0) = split.left;
        root->children.at(1) = split.right;
        root->header.count = 1;

        Guard meta_guard = store_->fix(meta_id_, Mode::Write);
        MetaNode* meta = as_meta(meta_guard.writable_bytes());
        BPTREE_ASSERT(meta->root == split.left, "root split, but the split node is not the root");
        meta->root = root_guard.id();
        meta->height = height + 1;
        if constexpr (kTracing) {
            emit(TraceKind::NewRoot, root_guard.id(), PageId::invalid(), split.separator);
        }
    }

    // Every new node comes from here. Pops the head of the tree's free list if there is one
    // (LIFO: the page freed last is reused first; with a buffer pool it is likely still in
    // memory), otherwise asks the store for a new page. Either way the page is zero-filled and
    // fixed in Write mode, exactly like store.allocate(), so callers format it as they like.
    [[nodiscard]] Guard allocate_node() {
        const PageId head = read_meta().free_list_head;  // Read first: no dirty meta on a miss
        if (!head.valid()) {
            return store_->allocate();
        }
        Guard guard = store_->fix(head, Mode::Write);
        const PageId next = as_free(guard.writable_bytes())->next_free;  // asserts type Free
        {
            Guard meta_guard = store_->fix(meta_id_, Mode::Write);
            as_meta(meta_guard.writable_bytes())->free_list_head = next;
        }
        std::ranges::fill(guard.writable_bytes(), std::byte{0});
        return guard;
    }

    // Every page that leaves the tree goes through here. Takes the guard by rvalue reference:
    // the caller hands the page over and cannot keep using it, and the page is not fixed a
    // second time to write the link. Pointers into the page (Leaf*, Inner*) the caller still
    // holds are dangling from here on.
    void free_node(Guard&& guard) {
        Guard page = std::move(guard);
        BPTREE_ASSERT(page.id() != meta_id_, "free_node on the meta page");
        // The guard handed over must be the only pin: anything else (a live iterator) would
        // keep reading a page that is now on the free list. The tree never frees through the
        // store, so the store's own "free while pinned" check can't see this; ask the store if
        // it can count pins (it does not have to, see PageStoreFor).
        if constexpr (requires(const Store& s, PageId id) { s.pin_count(id); }) {
            BPTREE_ASSERT(store_->pin_count(page.id()) == 1,
                          "free_node on a page that is still pinned elsewhere (a live iterator?)");
        }
        const auto bytes = page.writable_bytes();
#ifndef NDEBUG
        std::ranges::fill(bytes, kFreedPagePattern);
#endif
        FreeNode* node = format_free(bytes);
        Guard meta_guard = store_->fix(meta_id_, Mode::Write);
        MetaNode* meta = as_meta(meta_guard.writable_bytes());
        node->next_free = meta->free_list_head;
        meta->free_list_head = page.id();
        if constexpr (kTracing) {
            emit(TraceKind::PageFree, page.id());
        }
    }

    // Debug builds count every change of the tree's contents: a successful insert, every
    // insert_or_assign (an overwrite too), a successful erase. An iterator remembers the count
    // it was made at and asserts it is unchanged on every use (iterator.hpp). Not persistent
    // state, so it lives in the object, not in the meta page. Release builds (NDEBUG, the
    // same switch that turns BPTREE_ASSERT off) compile the counter and the checks out.
    void note_modification() noexcept {
#ifndef NDEBUG
        ++modifications_;
#endif
    }

    // The one place that changes the key count in the meta page. The meta page and the
    // leaf are different pages, so holding both guards at once is fine.
    // Takes a signed delta so erase can pass -1 through the same helper.
    void add_to_size(std::int64_t delta) {
        Guard meta_guard = store_->fix(meta_id_, Mode::Write);
        MetaNode* meta = as_meta(meta_guard.writable_bytes());
        meta->size += static_cast<std::uint64_t>(delta);  // wraps correctly for -1
    }

    // A copy of the meta page's fields. MetaNode is 80 trivially copyable bytes, and the
    // guard is gone when this returns, so a copy is the safe thing to hand out.
    [[nodiscard]] MetaNode read_meta() const {
        auto guard = store_->fix(meta_id_, Mode::Read);
        return *as_meta(guard.bytes());
    }

    // Non-owning: the store outlives the tree. A const tree still fixes pages through it.
    Store* store_;
    PageId meta_id_;
    [[no_unique_address]] Compare comp_;       // std::less costs zero bytes
    [[no_unique_address]] Observer observer_;  // NoopObserver costs zero bytes too
#ifndef NDEBUG
    std::uint64_t modifications_ = 0;  // see note_modification()
#endif
};

// The iterator requirements, checked where the tree is defined: a missing piece fails here,
// and the compiler error names the concept (read it from the bottom up).
static_assert(std::bidirectional_iterator<BTree<std::uint64_t, std::uint64_t>::iterator>);
static_assert(std::ranges::bidirectional_range<BTree<std::uint64_t, std::uint64_t>>);
static_assert(std::sentinel_for<BTree<std::uint64_t, std::uint64_t>::sentinel,
                                BTree<std::uint64_t, std::uint64_t>::iterator>);
static_assert(std::ranges::view<BTree<std::uint64_t, std::uint64_t>::range_type>);
}  // namespace bptree