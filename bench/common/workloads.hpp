//
// Created by luka-piljic on 17/12/2026.
//

#pragma once

// The benchmark workloads, written ONCE and templated on a contestant, so the tree and
// std::map run literally the same code: the same keys, the same probe order, the same seed.
// micro/ registers them for the tree alone (plus its scan variants), vs_stdmap/ for both.
//
// Keys: N distinct even numbers 0, 2, ..., 2(N-1), in an order fixed by a seed. Misses are
// the odd numbers in the same range, so a miss lands between two present keys, never outside
// the tree. Every key array is generated once per N (a function-static cache) and outside the
// timed loop.

#include <benchmark/benchmark.h>

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <vector>

namespace bench {

using U64 = std::uint64_t;
inline constexpr U64 kSeed = 42;

// ---- keys -------------------------------------------------------------------------------

enum class Keys : std::uint8_t { Random, Sequential, Probes, Misses };

// N keys of the given kind, generated once per (kind, N) and kept for the whole run.
inline const std::vector<U64>& keys(Keys kind, std::size_t n) {
    static std::map<std::pair<Keys, std::size_t>, std::vector<U64>> cache;
    auto [it, fresh] = cache.try_emplace({kind, n});
    std::vector<U64>& out = it->second;
    if (!fresh) {
        return out;
    }
    out.resize(n);
    std::iota(out.begin(), out.end(), U64{0});
    // Each kind has its own seed, so probes come in an order unrelated to the insert order.
    // std::map allocates its nodes in insert order: probing in that order would walk
    // neighbouring nodes on the heap and flatter it.
    std::mt19937_64 rng{kSeed + n + (static_cast<U64>(kind) << 32)};
    switch (kind) {
        case Keys::Random:
        case Keys::Probes:
            std::ranges::shuffle(out, rng);
            std::ranges::transform(out, out.begin(), [](U64 i) { return 2 * i; });
            break;
        case Keys::Sequential:
            std::ranges::transform(out, out.begin(), [](U64 i) { return 2 * i; });
            break;
        case Keys::Misses:
            std::ranges::shuffle(out, rng);
            std::ranges::transform(out, out.begin(), [](U64 i) { return 2 * i + 1; });
            break;
    }
    return out;
}

// How many random scan starts to cycle through. It has to be large: with a small set, short
// scans come back to the same few leaves while those are still cached, and the benchmark
// measures the cache instead of the container. 2^18 scans of 100 keys read about 400 MB of
// entries, far more than any L3, so a scan of a large container starts cold.
inline constexpr std::size_t kScanStarts = std::size_t{1} << 18;

// First keys for scans of `length` keys. Each start leaves room for a whole scan, so every
// scan reads exactly `length` keys. These are the keys themselves (2 * position), not
// indexes into the key array: looking the key up there would add a cache miss of its own.
inline const std::vector<U64>& scan_starts(std::size_t n, std::size_t length) {
    static std::map<std::pair<std::size_t, std::size_t>, std::vector<U64>> cache;
    auto [it, fresh] = cache.try_emplace({n, length});
    if (fresh) {
        std::mt19937_64 rng{kSeed + n + length};
        it->second.resize(kScanStarts);
        for (U64& start : it->second) {
            start = 2 * (rng() % (n - length));
        }
    }
    return it->second;
}

// ---- contestants ------------------------------------------------------------------------

// The tree: 8-byte keys and values on 4 KiB pages, the in-memory page store.
class TreeContestant {
   public:
    using Store = bptree::InMemoryPageStore<4096>;
    using Tree = bptree::BTree<U64, U64>;

    TreeContestant() : store_{std::make_unique<Store>(1)}, tree_{Tree::create(*store_)} {}

    bool insert(U64 k, U64 v) { return tree_.insert(k, v); }
    bool erase(U64 k) { return tree_.erase(k); }
    [[nodiscard]] std::optional<U64> get(U64 k) const { return tree_.get(k); }

    // Sum of the values in [lo, hi), with the iterator (the range view).
    [[nodiscard]] U64 sum_range(U64 lo, U64 hi) const {
        U64 sum = 0;
        for (const auto& [k, v] : tree_.range(lo, hi)) {
            sum += v;
        }
        return sum;
    }

    // The same with scan(callback): one call per leaf, a tight loop over the values.
    [[nodiscard]] U64 sum_scan(U64 lo, U64 hi) const {
        U64 sum = 0;
        tree_.scan(lo, hi, [&sum](std::span<const U64> /*keys*/, std::span<const U64> values) {
            for (const U64 v : values) {
                sum += v;
            }
        });
        return sum;
    }

    // The same backwards, through std::reverse_iterator: every *rit decrements a copy of
    // the iterator, which fixes the leaf once more.
    [[nodiscard]] U64 sum_reverse(U64 lo, U64 hi) const {
        U64 sum = 0;
        const auto first = std::make_reverse_iterator(tree_.lower_bound(hi));
        const auto last = std::make_reverse_iterator(tree_.lower_bound(lo));
        for (auto it = first; it != last; ++it) {
            sum += (*it).second;
        }
        return sum;
    }

    // Every page the tree uses (meta, inner, leaves, free list) times the page size.
    [[nodiscard]] std::size_t bytes() const { return tree_.stats().bytes_used; }

   private:
    std::unique_ptr<Store> store_;  // the store must not move; the contestant may
    Tree tree_;
};

// std::map with an allocator that counts the bytes of its nodes, for bytes per key.
template <typename T>
class CountingAllocator {
   public:
    using value_type = T;

    explicit CountingAllocator(std::size_t* counter) noexcept : counter_{counter} {}
    template <typename U>
    explicit CountingAllocator(const CountingAllocator<U>& other) noexcept
        : counter_{other.counter()} {}

    T* allocate(std::size_t n) {
        *counter_ += n * sizeof(T);
        return std::allocator<T>{}.allocate(n);
    }
    void deallocate(T* p, std::size_t n) noexcept {
        *counter_ -= n * sizeof(T);
        std::allocator<T>{}.deallocate(p, n);
    }

    [[nodiscard]] std::size_t* counter() const noexcept { return counter_; }

    template <typename U>
    bool operator==(const CountingAllocator<U>& other) const noexcept {
        return counter_ == other.counter();
    }

   private:
    std::size_t* counter_;
};

class MapContestant {
   public:
    using Map = std::map<U64, U64, std::less<>, CountingAllocator<std::pair<const U64, U64>>>;

    MapContestant()
        : bytes_{std::make_unique<std::size_t>(0)},
          map_{CountingAllocator<std::pair<const U64, U64>>{bytes_.get()}} {}

    bool insert(U64 k, U64 v) { return map_.emplace(k, v).second; }
    bool erase(U64 k) { return map_.erase(k) == 1; }
    [[nodiscard]] std::optional<U64> get(U64 k) const {
        const auto it = map_.find(k);
        return it == map_.end() ? std::nullopt : std::optional<U64>{it->second};
    }

    [[nodiscard]] U64 sum_range(U64 lo, U64 hi) const {
        U64 sum = 0;
        for (auto it = map_.lower_bound(lo); it != map_.end() && it->first < hi; ++it) {
            sum += it->second;
        }
        return sum;
    }

    // The map has no batch interface: its best is the same loop.
    [[nodiscard]] U64 sum_scan(U64 lo, U64 hi) const { return sum_range(lo, hi); }

    [[nodiscard]] U64 sum_reverse(U64 lo, U64 hi) const {
        U64 sum = 0;
        const auto first = std::make_reverse_iterator(map_.lower_bound(hi));
        const auto last = std::make_reverse_iterator(map_.lower_bound(lo));
        for (auto it = first; it != last; ++it) {
            sum += it->second;
        }
        return sum;
    }

    [[nodiscard]] std::size_t bytes() const { return *bytes_; }

   private:
    std::unique_ptr<std::size_t> bytes_;  // stable address for the allocator copies
    Map map_;
};

// ---- workloads --------------------------------------------------------------------------

inline std::size_t size_of(const benchmark::State& state) {
    return static_cast<std::size_t>(state.range(0));
}

// Items processed: `per_iteration` items in every iteration (keys inserted, keys scanned).
inline void set_items(benchmark::State& state, std::size_t per_iteration) {
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(per_iteration));
}

// A contestant holding the first n random keys (value = key), built outside any timing.
template <typename C>
std::unique_ptr<C> filled(std::size_t n) {
    auto c = std::make_unique<C>();
    for (const U64 k : keys(Keys::Random, n)) {
        c->insert(k, k);
    }
    return c;
}

template <typename C>
void report_bytes(benchmark::State& state, const C& c, std::size_t n) {
    state.counters["bytes_per_key"] =
        static_cast<double>(c.bytes()) / static_cast<double>(std::max<std::size_t>(n, 1));
}

// Builds a fresh contestant from n keys per iteration; reports the cost per key. The timer is
// paused while the contestant is destroyed: std::map frees one node per key and the tree one
// page per few hundred, so timing it would charge the map for something that is not an insert.
// One pause per n inserts costs nothing measurable.
template <typename C, Keys Kind>
void insert_n(benchmark::State& state) {
    const std::size_t n = size_of(state);
    const std::vector<U64>& ks = keys(Kind, n);
    for (auto _ : state) {
        auto c = std::make_unique<C>();
        for (const U64 k : ks) {
            benchmark::DoNotOptimize(c->insert(k, k));
        }
        benchmark::ClobberMemory();
        state.PauseTiming();
        c.reset();  // freeing the pages or nodes is not part of insert
        state.ResumeTiming();
    }
    set_items(state, n);
}

template <typename C>
void BM_InsertRandom(benchmark::State& state) {
    insert_n<C, Keys::Random>(state);
}

template <typename C>
void BM_InsertSequential(benchmark::State& state) {
    insert_n<C, Keys::Sequential>(state);
}

// One lookup per iteration, probes from a pre-shuffled array (no RNG in the loop).
template <typename C, Keys Probes>
void lookup(benchmark::State& state) {
    const std::size_t n = size_of(state);
    const auto c = filled<C>(n);
    const std::vector<U64>& probes = keys(Probes, n);
    std::size_t i = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(c->get(probes[i]));
        if (++i == probes.size()) {
            i = 0;
        }
    }
    state.SetItemsProcessed(state.iterations());
    report_bytes(state, *c, n);
}

template <typename C>
void BM_LookupHit(benchmark::State& state) {
    lookup<C, Keys::Probes>(state);
}

template <typename C>
void BM_LookupMiss(benchmark::State& state) {
    lookup<C, Keys::Misses>(state);
}

enum class ScanKind : std::uint8_t { Iterator, Callback, Reverse };

// One scan of exactly state.range(1) keys per iteration, from a random start; the values are
// summed so nothing is optimised away.
template <typename C, ScanKind Kind>
void scan(benchmark::State& state) {
    const std::size_t n = size_of(state);
    const auto length = static_cast<std::size_t>(state.range(1));
    const auto c = filled<C>(n);
    const std::vector<U64>& starts = scan_starts(n, length);
    std::size_t i = 0;
    for (auto _ : state) {
        const U64 lo = starts[i];
        const U64 hi = lo + 2 * length;  // the keys are the even numbers
        U64 sum = 0;
        if constexpr (Kind == ScanKind::Iterator) {
            sum = c->sum_range(lo, hi);
        } else if constexpr (Kind == ScanKind::Callback) {
            sum = c->sum_scan(lo, hi);
        } else {
            sum = c->sum_reverse(lo, hi);
        }
        benchmark::DoNotOptimize(sum);
        if (++i == starts.size()) {
            i = 0;
        }
    }
    set_items(state, length);
}

template <typename C>
void BM_ScanIterator(benchmark::State& state) {
    scan<C, ScanKind::Iterator>(state);
}

template <typename C>
void BM_ScanCallback(benchmark::State& state) {
    scan<C, ScanKind::Callback>(state);
}

template <typename C>
void BM_ScanReverse(benchmark::State& state) {
    scan<C, ScanKind::Reverse>(state);
}

// Erases all n keys in a random order of their own, not the insert order. The fresh contestant
// is built with the timer paused: one pause per n erases, so its cost is negligible next to the
// measured work.
template <typename C>
void BM_Erase(benchmark::State& state) {
    const std::size_t n = size_of(state);
    const std::vector<U64>& order = keys(Keys::Probes, n);
    for (auto _ : state) {
        state.PauseTiming();
        auto c = filled<C>(n);
        state.ResumeTiming();
        for (const U64 k : order) {
            benchmark::DoNotOptimize(c->erase(k));
        }
        state.PauseTiming();
        c.reset();  // freeing the pages or nodes is not part of erase
        state.ResumeTiming();
    }
    set_items(state, n);
}

}  // namespace bench
