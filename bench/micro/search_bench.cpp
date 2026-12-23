#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <bptree/btree/node.hpp>
#include <bptree/btree/node_search.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/page/page.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace {

constexpr std::size_t kPageSize = 4096;
using Key = std::uint64_t;
using Leaf = bptree::LeafNode<Key, std::uint64_t, kPageSize>;

// Baseline and leaf search the same number of keys, derived from the real layout.
constexpr std::size_t kN = Leaf::kCapacity;
constexpr Key kProbeRange = 2 * kN;  // keys are 0, 2, ..., 2(N-1): ~half hits, ~half misses

// Plain sorted array + std::lower_bound: the baseline.
void BM_StdLowerBound(benchmark::State& state) {
    std::array<Key, kN> keys{};
    for (std::size_t i = 0; i < kN; ++i) {
        keys.at(i) = static_cast<Key>(i * 2);
    }

    Key probe = 0;
    for (auto _ : state) {  // NOLINT(clang-analyzer-deadcode.DeadStores): benchmark loop idiom
        const auto* it = std::lower_bound(keys.begin(), keys.end(), probe);
        benchmark::DoNotOptimize(it);
        probe = (probe + 7) % kProbeRange;  // vary the probe so the search isn't constant-folded
    }
    state.SetLabel("n=" + std::to_string(kN));
}
BENCHMARK(BM_StdLowerBound);

// Same keys, but stored in a real leaf node inside a page.
void BM_LeafLowerBoundSlot(benchmark::State& state) {
    auto page = std::make_unique<bptree::Page<kPageSize>>();
    Leaf* leaf =
        bptree::format_leaf<Key, std::uint64_t>(std::span<std::byte, kPageSize>{page->bytes});
    for (std::size_t i = 0; i < kN; ++i) {
        leaf->keys.at(i) = static_cast<Key>(i * 2);
    }
    leaf->header.count = static_cast<std::uint16_t>(kN);

    Key probe = 0;
    for (auto _ : state) {  // NOLINT(clang-analyzer-deadcode.DeadStores): benchmark loop idiom
        auto slot = bptree::lower_bound_slot(*leaf, probe);
        benchmark::DoNotOptimize(slot);
        probe = (probe + 7) % kProbeRange;
    }
    state.SetLabel("n=" + std::to_string(kN));
}
BENCHMARK(BM_LeafLowerBoundSlot);

}  // namespace
