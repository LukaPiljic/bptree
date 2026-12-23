//
// Created by luka-piljic on 16/12/2026.
//

// Fill-factor experiment: how full do the leaves get for different insert orders, and
// what does the uneven rightmost split change? Builds a fresh tree for every (order, N,
// split policy), and prints one CSV line from stats() per tree. Nothing is timed, so this is
// a plain program, not a Google Benchmark. Fixed seeds: the output is the same on every run.
//
//   ./build/bench/bench/fill_factor/fill_factor_experiment > docs/data/fill-factor.csv

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/btree/stats.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <random>
#include <string_view>
#include <vector>

namespace {

using U64 = std::uint64_t;
using Store = bptree::InMemoryPageStore<4096>;  // the default page: 254 entries per leaf
using Tree = bptree::BTree<U64, U64>;
using bptree::SplitPolicy;

enum class Order : std::uint8_t { Ascending, Descending, Random, Clustered };

std::string_view order_name(Order order) {
    switch (order) {
        case Order::Ascending:
            return "ascending";
        case Order::Descending:
            return "descending";
        case Order::Random:
            return "random";
        case Order::Clustered:
            return "clustered";
    }
    return "?";
}

std::string_view policy_name(SplitPolicy policy) {
    return policy == SplitPolicy::Half ? "half" : "rightmost-append";
}

// N distinct keys in the given order. Clustered: runs of 1 to 100 consecutive keys, each run
// starting at a random point, the way time series from many sources arrive.
std::vector<U64> make_keys(Order order, std::size_t n, std::mt19937_64& rng) {
    std::vector<U64> keys(n);
    switch (order) {
        case Order::Ascending:
            std::iota(keys.begin(), keys.end(), U64{0});
            break;
        case Order::Descending:
            std::iota(keys.rbegin(), keys.rend(), U64{0});
            break;
        case Order::Random:
            std::iota(keys.begin(), keys.end(), U64{0});
            std::ranges::shuffle(keys, rng);
            break;
        case Order::Clustered: {
            // Draw run lengths until they add up to exactly n, so every key belongs to a
            // run. Then give each run its own range, [slot * 1000, slot * 1000 + length), with
            // the slots shuffled: the runs are disjoint and arrive in a random order.
            std::vector<U64> lengths;
            for (std::size_t left = n; left > 0; left -= lengths.back()) {
                lengths.push_back(std::min<U64>(1 + rng() % 100, left));
            }
            std::vector<U64> slots(lengths.size());
            std::iota(slots.begin(), slots.end(), U64{0});
            std::ranges::shuffle(slots, rng);
            std::size_t i = 0;
            for (std::size_t run = 0; run < lengths.size(); ++run) {
                for (U64 j = 0; j < lengths[run]; ++j) {
                    keys.at(i++) = slots[run] * 1000 + j;
                }
            }
            break;
        }
    }
    return keys;
}

void run(Order order, std::size_t n, SplitPolicy policy) {
    std::mt19937_64 rng{12345};
    const std::vector<U64> keys = make_keys(order, n, rng);
    Store store{1};
    Tree tree = Tree::create(store, bptree::MergePolicy::Eager, policy);
    for (const U64 k : keys) {
        (void)tree.insert(k, k);
    }
    const bptree::TreeStats s = tree.stats();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): plain CSV to stdout
    std::printf("%s,%zu,%s,%u,%llu,%.4f,%.2f\n", order_name(order).data(), n,
                policy_name(policy).data(), s.height, static_cast<unsigned long long>(s.leaf_count),
                s.leaf_fill(), s.bytes_per_key);
}

}  // namespace

int main() {
    std::puts("order,n,split_policy,height,leaves,avg_leaf_fill,bytes_per_key");
    for (const SplitPolicy policy : {SplitPolicy::Half, SplitPolicy::RightmostAppend}) {
        for (const std::size_t n : {std::size_t{100'000}, std::size_t{1'000'000}}) {
            for (const Order order :
                 {Order::Ascending, Order::Descending, Order::Random, Order::Clustered}) {
                run(order, n, policy);
            }
        }
    }
    return 0;
}
