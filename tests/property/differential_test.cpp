//
// Created by luka-piljic on 15/12/2026.
//

// Differential tests: a seeded random sequence of operations runs on the tree and on a
// std::map side by side, and every result is compared. validate() checks the structure,
// including page accounting, so a leaked page fails the run even though no answer changes,
// and every op checks that no page is left pinned (a leaked pin changes no answer either).
//
// Two kinds of test, each under both merge policies:
//   - random op mixes (insert, insert_or_assign, erase, get, contains, and the
//     scans: range, lower_bound, upper_bound, find) over five key distributions; the tree
//     grows and shrinks a little around a slowly rising size
//   - workloads that shrink the tree on purpose: drains in three orders, grow/shrink
//     cycles (free list reuse), range erase of the smallest keys, a steady state, and a
//     tiny key range where almost every op underflows, redistributes or merges
//
// Environment variables for local stress runs:
//   BPTREE_SEED=<n>          run only this seed instead of the committed seed set
//   BPTREE_OPS=<n>           number of operations per run (also: stop a replay early)
//   BPTREE_CHECK_EVERY=<n>   full check (validate + walk vs map) every n ops
//
//   BPTREE_SEED=42 BPTREE_OPS=1000000 ./build/asan/tests/property/bptree_property_tests
//       --gtest_filter='*Uniform*'   (one command)

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "support/page_census.hpp"
#include "support/pins.hpp"
#include "support/tree_walk.hpp"

namespace {

using U64 = std::uint64_t;
using bptree::MergePolicy;
using bptree::SplitPolicy;

// ---- configuration ---------------------------------------------------------------------

// DefaultOps and CheckEvery keep the committed suite fast under ASan: a full check is O(n),
// so checking after every op would make a run O(ops^2).
template <typename K, std::size_t P, U64 DefaultOps, U64 CheckEvery, MergePolicy Policy,
          SplitPolicy Split = SplitPolicy::Half>
struct Config {
    using Key = K;
    using Value = U64;
    static constexpr std::size_t kPageSize = P;
    static constexpr U64 kDefaultOps = DefaultOps;
    static constexpr U64 kCheckEvery = CheckEvery;
    static constexpr MergePolicy kPolicy = Policy;
    static constexpr SplitPolicy kSplit = Split;
};

constexpr MergePolicy kEager = MergePolicy::Eager;
constexpr MergePolicy kLazy = MergePolicy::OnlyWhenEmpty;
constexpr SplitPolicy kAppend = SplitPolicy::RightmostAppend;

// 4 KiB pages need ~250x the keys of 128-byte pages for the same height: more ops.
// OnlyWhenEmpty runs on two of the four shapes: the policy changes what erase does to the
// structure, not how keys compare, so the 16-byte key and the 256-byte page add little
// there, and the asan suite stays under two minutes. The uneven rightmost split runs on
// one small shape per merge policy: it only changes appends to the rightmost leaf, and the
// ascending distribution and the drains make plenty of those.
//
// With 8-byte keys every inner capacity is odd and none is the minimum of 4, so two shapes
// cover the split and merge arithmetic at the edges: 12-byte keys on 128 bytes (leaf 4,
// inner 4, the smallest nodes the static_asserts allow) and 24-byte keys on 256 bytes
// (leaf 7, inner 6). An even inner capacity is the only shape in which an inner merge fills
// the merged node exactly.
using Configs = ::testing::Types<
    Config<U64, 128, 2000, 10, kEager>, Config<U64, 256, 2000, 10, kEager>,
    Config<std::array<char, 16>, 256, 2000, 10, kEager>, Config<U64, 4096, 20000, 1000, kEager>,
    Config<U64, 128, 2000, 10, kLazy>, Config<U64, 4096, 20000, 1000, kLazy>,
    Config<U64, 128, 2000, 10, kEager, kAppend>, Config<U64, 256, 2000, 10, kLazy, kAppend>,
    Config<std::array<char, 12>, 128, 2000, 10, kEager>,
    Config<std::array<char, 12>, 128, 2000, 10, kLazy, kAppend>,
    Config<std::array<char, 24>, 256, 2000, 10, kEager>>;

template <typename Key>
constexpr std::string_view kKeyName = "u64";
template <>
constexpr std::string_view kKeyName<std::array<char, 12>> = "char12";
template <>
constexpr std::string_view kKeyName<std::array<char, 16>> = "char16";
template <>
constexpr std::string_view kKeyName<std::array<char, 24>> = "char24";

class ConfigNames {
   public:
    template <typename C>
    static std::string GetName(int /*index*/) {  // NOLINT(readability-identifier-naming): gtest API
        const char* policy = C::kPolicy == kEager ? "eager" : "lazy";
        const char* split = C::kSplit == kAppend ? "_append" : "";
        return std::string{kKeyName<typename C::Key>} + "_u64_" + std::to_string(C::kPageSize) +
               "_" + policy + split;
    }
};

constexpr std::array<U64, 10> kSeeds{1, 2, 3, 5, 8, 13, 21, 42, 1234, 987654321};
// The shrinking workloads are longer per seed and vary less between seeds: three seeds keep
// the committed suite fast under ASan. BPTREE_SEED still picks any seed for a local run.
constexpr std::array<U64, 3> kWorkloadSeeds{1, 42, 987654321};

std::optional<U64> env_u64(const char* name) {
    const char* text = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read once, no setenv
    if (text == nullptr) {
        return std::nullopt;
    }
    const std::string_view view{text};
    U64 value = 0;
    const auto [end, error] = std::from_chars(view.data(), view.data() + view.size(), value);
    if (error != std::errc{} || end != view.data() + view.size()) {
        ADD_FAILURE() << name << " is not a number: " << text;
        return std::nullopt;
    }
    return value;
}

// ---- keys ------------------------------------------------------------------------------

template <typename Key>
Key make_key(U64 n);

template <>
U64 make_key<U64>(U64 n) {
    return n;
}

// The number in base 64, most significant digit first and zero padded, with the 64 digits
// '0' (48) to 'o' (111): consecutive and positive whether char is signed or not, so
// lexicographic order equals numeric order. 11 digits hold 66 bits, so every U64 fits even in
// the 12-byte key; longer keys get leading '0' digits.
template <std::size_t N>
std::array<char, N> make_char_key(U64 n) {
    static_assert(N >= 11, "11 base-64 digits are needed for a 64-bit number");
    std::array<char, N> key{};
    for (std::size_t i = N; i-- > 0; n >>= 6U) {
        key.at(i) = static_cast<char>('0' + (n & 0x3FU));
    }
    return key;
}

template <>
std::array<char, 12> make_key<std::array<char, 12>>(U64 n) {
    return make_char_key<12>(n);
}
template <>
std::array<char, 16> make_key<std::array<char, 16>>(U64 n) {
    return make_char_key<16>(n);
}
template <>
std::array<char, 24> make_key<std::array<char, 24>>(U64 n) {
    return make_char_key<24>(n);
}

enum class Dist : std::uint8_t { UniformLarge, UniformSmall, Ascending, Descending, Clustered };

const char* dist_name(Dist dist) {
    switch (dist) {
        case Dist::UniformLarge:
            return "uniform-large";
        case Dist::UniformSmall:
            return "uniform-small";
        case Dist::Ascending:
            return "ascending";
        case Dist::Descending:
            return "descending";
        case Dist::Clustered:
            return "clustered";
    }
    return "?";
}

enum class Workload : std::uint8_t {
    DrainRandom,
    DrainAscending,
    DrainDescending,
    GrowShrinkCycles,
    RangeErase,
    SteadyState,
    SmallRangeChurn,
};

const char* workload_name(Workload workload) {
    switch (workload) {
        case Workload::DrainRandom:
            return "drain-random";
        case Workload::DrainAscending:
            return "drain-ascending";
        case Workload::DrainDescending:
            return "drain-descending";
        case Workload::GrowShrinkCycles:
            return "grow-shrink-cycles";
        case Workload::RangeErase:
            return "range-erase";
        case Workload::SteadyState:
            return "steady-state";
        case Workload::SmallRangeChurn:
            return "small-range-churn";
    }
    return "?";
}

// Produces the key numbers for writes and lookups. Lookups pick, half the time, a number
// written earlier (mostly hits) and otherwise any number in the range seen so far
// (mostly misses for sparse distributions).
class KeySource {
   public:
    KeySource(Dist dist, std::mt19937_64& rng) : dist_{dist}, rng_{&rng} {}

    U64 next_write() {
        const U64 n = generate();
        lo_ = std::min(lo_, n);
        hi_ = std::max(hi_, n);
        written_.push_back(n);
        return n;
    }

    U64 next_lookup() {
        if (written_.empty()) {
            return (*rng_)();
        }
        if ((*rng_)() % 2 == 0) {
            return written_.at((*rng_)() % written_.size());
        }
        return lo_ + (*rng_)() % (hi_ - lo_ + 1);
    }

   private:
    U64 generate() {
        switch (dist_) {
            case Dist::UniformLarge:
                return (*rng_)();  // almost every insert is new
            case Dist::UniformSmall:
                return (*rng_)() % 500;  // many duplicates and overwrites
            case Dist::Ascending:
                return counter_++;
            case Dist::Descending:
                return kDescendingStart - counter_++;
            case Dist::Clustered:
                // Runs of 1..50 consecutive keys starting anywhere: splits at the right edge
                // of a run and in the middle of earlier ones.
                if (run_left_ == 0) {
                    run_next_ = (*rng_)() % 1'000'000;
                    run_left_ = 1 + (*rng_)() % 50;
                }
                --run_left_;
                return run_next_++;
        }
        return 0;
    }

    static constexpr U64 kDescendingStart = U64{1} << 40U;

    Dist dist_;
    std::mt19937_64* rng_;
    std::vector<U64> written_;
    U64 lo_ = ~U64{0};
    U64 hi_ = 0;
    U64 counter_ = 0;
    U64 run_next_ = 0;
    U64 run_left_ = 0;
};

// ---- the driver ------------------------------------------------------------------------

template <typename C>
class Differential : public ::testing::Test {
   protected:
    using Key = typename C::Key;
    using Value = typename C::Value;
    using Store = bptree::InMemoryPageStore<C::kPageSize>;
    using Tree = bptree::BTree<Key, Value, std::less<>, C::kPageSize>;
    using Map = std::map<Key, Value, std::less<>>;

    static void run_all_seeds(Dist dist) {
        for_each_seed(kSeeds, [dist](const Run& run) { run_mix(dist, run); });
    }

    static void run_all_seeds(Workload workload) {
        for_each_seed(kWorkloadSeeds, [workload](const Run& run) { run_workload(workload, run); });
    }

   private:
    // One run: a struct, so seed, op count and check interval can't be swapped by mistake.
    struct Run {
        U64 seed;
        U64 ops;
        U64 check_every;
    };

    template <std::size_t N, typename Body>
    static void for_each_seed(const std::array<U64, N>& seeds, Body body) {
        const std::optional<U64> seed = env_u64("BPTREE_SEED");
        const U64 ops = env_u64("BPTREE_OPS").value_or(C::kDefaultOps);
        // Long local runs (more ops than the default) check every 10,000 ops.
        const U64 default_every = ops <= C::kDefaultOps ? C::kCheckEvery : 10'000;
        const U64 every = std::max<U64>(1, env_u64("BPTREE_CHECK_EVERY").value_or(default_every));
        if (seed.has_value()) {
            body(Run{.seed = *seed, .ops = ops, .check_every = every});
            return;
        }
        for (const U64 s : seeds) {
            body(Run{.seed = s, .ops = ops, .check_every = every});
            if (::testing::Test::HasFailure()) {
                return;  // the first failing seed is the one to replay
            }
        }
    }

    // Printed BEFORE the run: a BPTREE_ASSERT aborts the process, and anything printed only
    // on failure (SCOPED_TRACE included) would be lost.
    static void announce(const char* what, const Run& run) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): plain stderr, flushed per line
        std::fprintf(stderr, "[differential] config=%s run=%s seed=%llu ops=%llu\n",
                     ConfigNames::GetName<C>(0).c_str(), what,
                     static_cast<unsigned long long>(run.seed),
                     static_cast<unsigned long long>(run.ops));
    }

    static void report_done(const Tree& tree) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): see announce()
        std::fprintf(stderr, "[differential]   done: size=%llu height=%u\n",
                     static_cast<unsigned long long>(tree.size()), tree.height());
    }

    // Both sides of one run, plus the op counter used in failure messages.
    struct Sides {
        Store store{1};
        Tree tree = Tree::create(store, C::kPolicy, C::kSplit);
        Map map;
        U64 op = 0;
    };

    static void run_mix(Dist dist, const Run& run) {
        announce(dist_name(dist), run);
        Sides s;
        std::mt19937_64 rng{run.seed};
        KeySource keys{dist, rng};

        for (; s.op < run.ops; ++s.op) {
            if (!apply_one(s, keys, rng)) {
                return;
            }
            bptree::test::expect_no_pins(s.store);
            if ((s.op + 1) % run.check_every == 0 && !full_check(s)) {
                return;
            }
        }
        (void)full_check(s);
        report_done(s.tree);
    }

    // One random operation on both sides: 30% insert, 10% insert_or_assign, 22% erase,
    // 15% get, 8% contains, 6% range or scan(callback), 9% lower_bound / upper_bound / find.
    // Returns false (after reporting) on a mismatch.
    static bool apply_one(Sides& s, KeySource& keys, std::mt19937_64& rng) {
        const U64 roll = rng() % 100;
        const Value value = rng();
        if (roll < 40) {
            return apply_write(s, make_key<Key>(keys.next_write()), value, roll < 30);
        }
        if (roll < 62) {
            return apply_erase(s, erase_key(s.map, keys.next_lookup(), rng));
        }
        if (roll < 85) {
            return apply_read(s, make_key<Key>(keys.next_lookup()), roll < 77);
        }
        if (roll < 91) {
            const Key lo = make_key<Key>(keys.next_lookup());
            const Key hi = range_end(s.map, lo, rng);
            return roll % 2 == 0 ? apply_range(s, lo, hi) : apply_scan(s, lo, hi);
        }
        return apply_bound(s, make_key<Key>(keys.next_lookup()), static_cast<Bound>(roll % 3));
    }

    // ---- scans ---------------------------------------------------------------------------

    // An upper bound for a range from lo: the key up to 64 entries after lo in the map, so
    // ranges are short (O(64) per op) but usually not empty, whatever the key distribution.
    // Past the last key: the largest possible key, which is never inserted.
    static Key range_end(const Map& map, const Key& lo, std::mt19937_64& rng) {
        auto it = map.lower_bound(lo);
        for (U64 steps = rng() % 64; steps > 0 && it != map.end(); --steps) {
            ++it;
        }
        return it == map.end() ? make_key<Key>(~U64{0}) : it->first;
    }

    // range(lo, hi) against the map's [lower_bound(lo), lower_bound(hi)), element by element.
    static bool apply_range(const Sides& s, const Key& lo, const Key& hi) {
        auto expected = s.map.lower_bound(lo);
        const auto expected_end = s.map.lower_bound(hi);
        std::size_t n = 0;
        for (const auto& [k, v] : s.tree.range(lo, hi)) {
            const bool same =
                expected != expected_end && k == expected->first && v == expected->second;
            EXPECT_TRUE(same) << "range entry " << n << " differs at op " << s.op;
            if (!same) {
                return false;
            }
            ++expected;
            ++n;
        }
        EXPECT_TRUE(expected == expected_end) << "range ends early at op " << s.op;
        return expected == expected_end;
    }

    // scan(lo, hi, f): the spans of all calls, flattened, against the same map range.
    static bool apply_scan(const Sides& s, const Key& lo, const Key& hi) {
        std::vector<std::pair<Key, Value>> got;
        s.tree.scan(lo, hi, [&got](std::span<const Key> ks, std::span<const Value> vs) {
            for (std::size_t i = 0; i < ks.size(); ++i) {
                got.emplace_back(ks[i], vs[i]);
            }
        });
        const std::vector<std::pair<Key, Value>> want(s.map.lower_bound(lo), s.map.lower_bound(hi));
        EXPECT_TRUE(got == want) << "scan differs at op " << s.op;
        return got == want;
    }

    enum class Bound : std::uint8_t { Lower, Upper, Find };

    static typename Tree::iterator tree_bound(const Tree& tree, const Key& key, Bound bound) {
        switch (bound) {
            case Bound::Lower:
                return tree.lower_bound(key);
            case Bound::Upper:
                return tree.upper_bound(key);
            case Bound::Find:
                break;
        }
        return tree.find(key);
    }

    static typename Map::const_iterator map_bound(const Map& map, const Key& key, Bound bound) {
        switch (bound) {
            case Bound::Lower:
                return map.lower_bound(key);
            case Bound::Upper:
                return map.upper_bound(key);
            case Bound::Find:
                break;
        }
        return map.find(key);
    }

    // lower_bound, upper_bound or find: the same end-ness and the same key and value.
    static bool apply_bound(const Sides& s, const Key& key, Bound bound) {
        const auto got = tree_bound(s.tree, key, bound);
        const auto want = map_bound(s.map, key, bound);
        const bool got_end = got == s.tree.end();
        const bool same = got_end == (want == s.map.end()) &&
                          (got_end || (got.key() == want->first && got.value() == want->second));
        EXPECT_TRUE(same) << "bound " << static_cast<int>(bound) << " differs at op " << s.op;
        return same;
    }

    // Half the erase keys are present in the map (the first key at or after a random
    // point), half are any lookup key, so both hits and misses are frequent. With uniform
    // random keys from a large range almost every erase would miss, and the test would
    // spend its time on the trivial path.
    static Key erase_key(const Map& map, U64 n, std::mt19937_64& rng) {
        const Key key = make_key<Key>(n);
        if (map.empty() || rng() % 2 == 0) {
            return key;
        }
        const auto it = map.lower_bound(key);
        return it == map.end() ? map.begin()->first : it->first;
    }

    static bool apply_erase(Sides& s, const Key& key) {
        const bool expected = s.map.erase(key) == 1;
        const bool got = s.tree.erase(key);
        EXPECT_EQ(got, expected) << "erase at op " << s.op;
        return got == expected;
    }

    // insert (keep the old value) or insert_or_assign (overwrite): the bool results must match.
    static bool apply_write(Sides& s, const Key& key, const Value& value, bool keep) {
        const bool expected =
            keep ? s.map.insert({key, value}).second : s.map.insert_or_assign(key, value).second;
        const bool got = keep ? s.tree.insert(key, value) : s.tree.insert_or_assign(key, value);
        EXPECT_EQ(got, expected) << (keep ? "insert" : "insert_or_assign") << " at op " << s.op;
        return got == expected;
    }

    // get (value or nullopt) or contains (bool) against map.find.
    static bool apply_read(const Sides& s, const Key& key, bool use_get) {
        const auto it = s.map.find(key);
        if (use_get) {
            const std::optional<Value> expected =
                it == s.map.end() ? std::nullopt : std::optional<Value>{it->second};
            const std::optional<Value> got = s.tree.get(key);
            EXPECT_EQ(got, expected) << "get at op " << s.op;
            return got == expected;
        }
        const bool got = s.tree.contains(key);
        EXPECT_EQ(got, it != s.map.end()) << "contains at op " << s.op;
        return got == (it != s.map.end());
    }

    // The iterator's full scan against the walk, and a full reverse scan against the map.
    static void check_scans(const Sides& s, const std::vector<std::pair<Key, Value>>& entries) {
        const std::vector<std::pair<Key, Value>> scanned(s.tree.begin(), s.tree.end());
        EXPECT_TRUE(scanned == entries) << "iterator scan differs from the walk after op " << s.op;
        EXPECT_TRUE(std::ranges::equal(s.tree | std::views::reverse, s.map | std::views::reverse,
                                       [](const auto& a, const auto& b) {
                                           return a.first == b.first && a.second == b.second;
                                       }))
            << "reverse scan differs from the map after op " << s.op;
        bptree::test::expect_no_pins(s.store);
    }

    // validate(), size, and the whole leaf chain against the map, element by element. Every op
    // also checks that no page is left pinned (expect_no_pins).
    //
    // The leaf chain is read twice: by the iterator, and by tree_walk.hpp, which walks
    // next_leaf without it. The walk is an independent oracle, so a bug that the iterator and
    // the map comparison could both hide (a skipped empty leaf, say) still shows. A full
    // reverse scan checks the prev_leaf links the same way.
    static bool full_check(Sides& s) {
        s.tree.validate();
        EXPECT_EQ(s.tree.size(), s.map.size()) << "size after op " << s.op;
        const auto entries = bptree::test::collect_entries(s.store, s.tree);
        check_scans(s, entries);
        EXPECT_EQ(entries.size(), s.map.size()) << "walk length after op " << s.op;
        auto it = s.map.begin();
        for (std::size_t i = 0; i < entries.size() && it != s.map.end(); ++i, ++it) {
            const bool same =
                entries.at(i).first == it->first && entries.at(i).second == it->second;
            EXPECT_TRUE(same) << "entry " << i << " differs after op " << s.op;
            if (!same) {
                return false;
            }
        }
        return !::testing::Test::HasFailure();
    }

    // ---- shrinking workloads ------------------------------------------------------------

    // Size of the tree the workloads grow to: half the default op count, so a drain costs
    // about as much as one op mix run.
    static U64 target_size(const Run& run) { return std::max<U64>(10, run.ops / 2); }

    static bool insert_random(Sides& s, std::mt19937_64& rng) {
        const Key key = make_key<Key>(rng() % range_);
        const bool ok = apply_write(s, key, rng(), true);
        return ok && after_op(s);
    }

    // The point is drawn from the insert range, so a present key is a random one: a full
    // 64-bit number would lie above every key and erase_key would always fall back to the
    // smallest key.
    static bool erase_present(Sides& s, std::mt19937_64& rng) {
        const Key key = erase_key(s.map, rng() % range_, rng);
        return apply_erase(s, key) && after_op(s);
    }

    // Counts the op and runs the full check every check_every ops.
    static bool after_op(Sides& s) {
        bptree::test::expect_no_pins(s.store);
        ++s.op;
        return s.op % check_every_ != 0 || full_check(s);
    }

    // After a drain: height 1, size 0, and every page but the meta page and the root leaf is
    // on the free list (the census sees what no answer can: leaked or stranded pages).
    static void expect_drained(Sides& s) {
        ASSERT_TRUE(full_check(s));
        const bptree::test::Census census = bptree::test::take_census(s.store, s.tree);
        EXPECT_EQ(census.height, 1U) << "after op " << s.op;
        EXPECT_EQ(census.keys, 0U) << "after op " << s.op;
        EXPECT_EQ(census.free_pages, s.store.allocated_page_count() - 2) << "after op " << s.op;
    }

    static void grow(Sides& s, std::mt19937_64& rng, U64 size) {
        while (s.map.size() < size) {
            ASSERT_TRUE(insert_random(s, rng));
        }
    }

    static void shrink(Sides& s, std::mt19937_64& rng, U64 size) {
        while (s.map.size() > size) {
            ASSERT_TRUE(erase_present(s, rng));
        }
    }

    // Erases every key, in key order, reverse key order or a random order.
    static void drain(Sides& s, std::mt19937_64& rng, Workload order) {
        std::vector<Key> keys;
        for (const auto& [k, v] : s.map) {
            keys.push_back(k);
        }
        if (order == Workload::DrainDescending) {
            std::ranges::reverse(keys);
        } else if (order == Workload::DrainRandom) {
            std::ranges::shuffle(keys, rng);
        }
        for (const Key& k : keys) {
            ASSERT_TRUE(apply_erase(s, k) && after_op(s));
        }
    }

    // Range erase: repeatedly erase the smallest tenth of the keys, like dropping the oldest
    // timestamps. Whole leaves empty at the left edge of the tree.
    static void range_erase(Sides& s) {
        while (!s.map.empty()) {
            const std::size_t n = std::max<std::size_t>(1, s.map.size() / 10);
            for (std::size_t i = 0; i < n; ++i) {
                // A copy: apply_erase erases from the map first, which would free the key a
                // reference into the map points to.
                const Key smallest = s.map.begin()->first;
                ASSERT_TRUE(apply_erase(s, smallest) && after_op(s));
            }
        }
    }

    // Steady state: inserts and erases balance around a fixed size. Above the target a third
    // of the ops insert and two thirds erase; half the erases miss (erase_key), so on average
    // each op adds 1/3 of a key and removes 1/3.
    static void steady(Sides& s, std::mt19937_64& rng, U64 ops) {
        for (U64 i = 0; i < ops; ++i) {
            const bool ok = s.map.size() < target_ || rng() % 3 == 0 ? insert_random(s, rng)
                                                                     : erase_present(s, rng);
            ASSERT_TRUE(ok);
        }
    }

    static void run_workload(Workload workload, const Run& run) {
        announce(workload_name(workload), run);
        Sides s;
        std::mt19937_64 rng{run.seed};
        check_every_ = run.check_every;
        target_ = target_size(run);
        range_ = U64{1} << 40U;
        switch (workload) {
            case Workload::DrainRandom:
            case Workload::DrainAscending:
            case Workload::DrainDescending:
                grow(s, rng, target_);
                drain(s, rng, workload);
                expect_drained(s);
                break;
            case Workload::GrowShrinkCycles:
                for (int cycle = 0; cycle < 4 && !::testing::Test::HasFailure(); ++cycle) {
                    grow(s, rng, target_);
                    shrink(s, rng, target_ / 10);
                }
                shrink(s, rng, 0);
                expect_drained(s);
                break;
            case Workload::RangeErase:
                grow(s, rng, target_);
                range_erase(s);
                expect_drained(s);
                break;
            case Workload::SteadyState:
                grow(s, rng, target_);
                steady(s, rng, run.ops);
                break;
            case Workload::SmallRangeChurn:
                // Keys in [0, 500), half the ops erase: the tree stays tiny but underflows,
                // redistributes and merges on almost every op.
                target_ = 250;
                range_ = 500;
                steady(s, rng, run.ops);
                break;
        }
        (void)full_check(s);
        report_done(s.tree);
    }

    // Per-run settings for the workload helpers (one run at a time per process).
    static inline U64 check_every_ = 1;
    static inline U64 target_ = 0;  // the size grow() and steady() aim for
    static inline U64 range_ = 1;   // insert keys are drawn from [0, range_)
};

TYPED_TEST_SUITE(Differential, Configs, ConfigNames);

TYPED_TEST(Differential, UniformLarge) { TestFixture::run_all_seeds(Dist::UniformLarge); }
TYPED_TEST(Differential, UniformSmall) { TestFixture::run_all_seeds(Dist::UniformSmall); }
TYPED_TEST(Differential, Ascending) { TestFixture::run_all_seeds(Dist::Ascending); }
TYPED_TEST(Differential, Descending) { TestFixture::run_all_seeds(Dist::Descending); }
TYPED_TEST(Differential, Clustered) { TestFixture::run_all_seeds(Dist::Clustered); }

TYPED_TEST(Differential, DrainRandom) { TestFixture::run_all_seeds(Workload::DrainRandom); }
TYPED_TEST(Differential, DrainAscending) { TestFixture::run_all_seeds(Workload::DrainAscending); }
TYPED_TEST(Differential, DrainDescending) { TestFixture::run_all_seeds(Workload::DrainDescending); }
TYPED_TEST(Differential, GrowShrinkCycles) {
    TestFixture::run_all_seeds(Workload::GrowShrinkCycles);
}
TYPED_TEST(Differential, RangeErase) { TestFixture::run_all_seeds(Workload::RangeErase); }
TYPED_TEST(Differential, SteadyState) { TestFixture::run_all_seeds(Workload::SteadyState); }
TYPED_TEST(Differential, SmallRangeChurn) { TestFixture::run_all_seeds(Workload::SmallRangeChurn); }

}  // namespace
