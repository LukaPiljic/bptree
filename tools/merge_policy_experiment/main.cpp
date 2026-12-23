//
// Created by luka-piljic on 16/12/2026.
//

// merge_policy_experiment: what Eager and OnlyWhenEmpty do to space under delete-heavy
// workloads. Prints CSV to stdout, one line per phase.
//
//   merge_policy_experiment [keys] [seed]          (defaults: 1000000 42)
//   ./build/release/tools/merge_policy_experiment/merge_policy_experiment
//       > docs/data/merge-policy-space.csv        (one command)
//
// For each policy and workload, on a fresh tree with 4 KiB pages and 8-byte keys and values:
//   load      insert <keys> distinct random keys
//   workload  random-erase: erase a random 90% of the keys
//             range-erase:  erase the smallest 90% (like dropping the oldest timestamps)
//             steady:       <keys> ops, 50% insert of a new key, 50% erase of a present one
//   refill    insert new random keys until the tree holds <keys> again
//
// It counts pages, not time: page counts are exact and the same on every machine with the same
// standard library (std::ranges::shuffle is not portable across them). Timing the two
// policies is still open: the benchmarks use Eager only.

#include <algorithm>
#include <array>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <bptree/page/page_guard.hpp>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "support/page_census.hpp"

namespace {

using U64 = std::uint64_t;
constexpr std::size_t kPageSize = 4096;
using Store = bptree::InMemoryPageStore<kPageSize>;
using Tree = bptree::BTree<U64, U64, std::less<>, kPageSize>;

constexpr std::size_t kScanLength = 10'000;  // keys in the simulated range scan

std::optional<U64> parse(std::string_view text) {
    U64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

enum class Workload : std::uint8_t { RandomErase, RangeErase, Steady };

const char* workload_name(Workload workload) {
    switch (workload) {
        case Workload::RandomErase:
            return "random-erase";
        case Workload::RangeErase:
            return "range-erase";
        case Workload::Steady:
            return "steady";
    }
    return "?";
}

const char* policy_name(bptree::MergePolicy policy) {
    return policy == bptree::MergePolicy::Eager ? "eager" : "only-when-empty";
}

// The entry count of every leaf, left to right: start at the leftmost leaf (always child 0)
// and follow the leaf chain.
std::vector<std::size_t> leaf_counts(Store& store, const Tree& tree) {
    bptree::PageId id = tree.root_id();
    for (std::uint32_t level = tree.height() - 1; level > 0; --level) {
        const auto guard = store.fix(id, bptree::Mode::Read);
        id = bptree::as_inner<U64>(guard.bytes())->children.at(0);
    }
    std::vector<std::size_t> counts;
    while (id.valid()) {
        const auto guard = store.fix(id, bptree::Mode::Read);
        const auto* leaf = bptree::as_leaf<U64, U64>(guard.bytes());
        counts.push_back(leaf->header.count);
        id = leaf->header.next_leaf;
    }
    return counts;
}

// How many leaves a scan of kScanLength consecutive keys touches, starting at the median
// key: the scan cost that sparse leaves raise.
std::size_t leaves_per_scan(Store& store, const Tree& tree) {
    const std::vector<std::size_t> counts = leaf_counts(store, tree);
    std::size_t skip = tree.size() / 2;  // entries before the scan's first key
    std::size_t i = 0;
    while (i < counts.size() && skip >= counts.at(i)) {
        skip -= counts.at(i++);
    }
    std::size_t left = kScanLength + skip;  // the first leaf's entries before the start count
    std::size_t touched = 0;
    for (; i < counts.size() && left > 0; ++i) {
        left -= std::min(left, counts.at(i));
        ++touched;
    }
    return touched;
}

// One experiment: a tree, the keys it holds (in no order), and the random source.
class Run {
   public:
    Run(bptree::MergePolicy policy, Workload workload, U64 seed)
        : policy_{policy}, workload_{workload}, rng_{seed} {}

    void execute(std::size_t target) {
        fill_to(target);
        report("load");
        switch (workload_) {
            case Workload::RandomErase:
                std::ranges::shuffle(keys_, rng_);
                erase_front(keys_.size() * 9 / 10);
                break;
            case Workload::RangeErase:
                std::ranges::sort(keys_);
                erase_front(keys_.size() * 9 / 10);
                break;
            case Workload::Steady:
                steady(target);
                break;
        }
        report(workload_name(workload_));
        fill_to(target);
        report("refill");
    }

    static void print_header() {
        std::cout << "policy,workload,phase,keys,height,tree_pages,leaves,free_pages,store_pages,"
                     "avg_leaf_fill,leaves_per_10k_scan\n";
    }

   private:
    // Inserts new random keys until the tree holds `target` keys. A duplicate (one in 2^64
    // odds per draw) is simply drawn again.
    void fill_to(std::size_t target) {
        while (keys_.size() < target) {
            insert_new();
        }
    }

    void insert_new() {
        const U64 key = rng_();
        if (tree_.insert(key, key)) {
            keys_.push_back(key);
        }
    }

    // Erases keys_[0, n) in their current order, then drops them from keys_.
    void erase_front(std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            (void)tree_.erase(keys_.at(i));
        }
        keys_.erase(keys_.begin(), keys_.begin() + static_cast<std::ptrdiff_t>(n));
    }

    // `ops` operations, each an insert of a new key or an erase of a random present key.
    void steady(std::size_t ops) {
        for (std::size_t op = 0; op < ops; ++op) {
            if (keys_.empty() || rng_() % 2 == 0) {
                insert_new();
                continue;
            }
            const std::size_t i = rng_() % keys_.size();
            (void)tree_.erase(keys_.at(i));
            keys_.at(i) = keys_.back();  // swap-remove: order doesn't matter here
            keys_.pop_back();
        }
    }

    void report(const char* phase) {
        const bptree::test::Census census = bptree::test::take_census(store_, tree_);
        if (census.keys != keys_.size() || tree_.size() != keys_.size()) {
            std::cerr << "key count mismatch in phase " << phase << "\n";
            std::exit(1);  // NOLINT(concurrency-mt-unsafe): single threaded tool
        }
        std::array<char, 16> fill{};
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fixed precision, no iostream state
        std::snprintf(fill.data(), fill.size(), "%.4f", census.avg_leaf_fill);
        std::cout << policy_name(policy_) << ',' << workload_name(workload_) << ',' << phase << ','
                  << census.keys << ',' << census.height << ',' << census.tree_pages() << ','
                  << census.leaves() << ',' << census.free_pages << ','
                  << store_.allocated_page_count() << ',' << fill.data() << ','
                  << leaves_per_scan(store_, tree_) << '\n';
    }

    bptree::MergePolicy policy_;
    Workload workload_;
    std::mt19937_64 rng_;
    Store store_{1};
    Tree tree_ = Tree::create(store_, policy_);
    std::vector<U64> keys_;
};

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    const std::optional<U64> keys = args.size() > 1 ? parse(args[1]) : 1'000'000;
    const std::optional<U64> seed = args.size() > 2 ? parse(args[2]) : 42;
    if (args.size() > 3 || !keys || !seed || *keys < 10) {
        std::cerr << "usage: merge_policy_experiment [keys >= 10] [seed]\n";
        return 2;
    }

    Run::print_header();
    for (const auto policy : {bptree::MergePolicy::Eager, bptree::MergePolicy::OnlyWhenEmpty}) {
        for (const auto workload :
             {Workload::RandomErase, Workload::RangeErase, Workload::Steady}) {
            Run{policy, workload, *seed}.execute(*keys);
        }
    }
    return 0;
}
