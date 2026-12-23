//
// Created by luka-piljic on 16/12/2026.
//

// bptree_repl: a tiny interactive shell over one tree, for live demos and for poking at edge
// cases by hand. Reads one command per line from stdin, so a demo can be a script:
//
//   printf 'fill 200 rand\nstats\nvalidate\n' | ./build/debug/tools/repl/bptree_repl
//
// The tree: 8-byte keys and values on 256-byte pages (14 entries per leaf), so a few hundred
// keys already give height 3. Type `help` for the commands.
//
// Bad input (an unknown command, a missing or non-numeric argument) prints an error and the
// shell goes on: typos are user errors, not broken invariants. A broken invariant (validate)
// still aborts, as everywhere else in the repo.

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/dot.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using U64 = std::uint64_t;
constexpr std::size_t kPageSize = 256;
using Store = bptree::InMemoryPageStore<kPageSize>;
using Tree = bptree::BTree<U64, U64, std::less<>, kPageSize>;

constexpr std::size_t kDefaultScanLimit = 20;
constexpr U64 kDescendingStart = 1'000'000'000;  // `fill n desc` on an empty tree starts here
constexpr U64 kRandomRange = 1'000'000'000;      // `fill n rand` draws keys from [0, this)

constexpr std::string_view kHelp = R"(commands:
  insert k v          insert k with value v (kept if k exists)
  get k               the value of k
  del k               erase k
  scan lo hi [n]      keys in [lo, hi), at most n lines (default 20)
  rscan lo hi [n]     the same, largest key first
  fill n asc|desc|rand  insert n keys: after the largest, before the smallest, or random
  stats               node counts and fill per level
  validate            check every invariant (aborts on a broken one)
  dump [file]         the tree as Graphviz, to stdout or a file (dot -Tsvg)
  reset [half|append] [eager|lazy]  a fresh, empty tree with these policies
  help                this text
  quit                leave (end of input works too)
)";

std::optional<U64> parse_u64(std::string_view text) {
    U64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

class Repl {
   public:
    Repl() { reset(bptree::SplitPolicy::Half, bptree::MergePolicy::Eager); }

    // Runs one line. Returns false for quit.
    bool run(const std::string& line) {
        std::istringstream in{line};
        std::string command;
        if (!(in >> command) || command.starts_with('#')) {
            return true;  // blank line or comment
        }
        std::vector<std::string> args;
        for (std::string arg; in >> arg;) {
            args.push_back(arg);
        }
        if (command == "quit" || command == "exit") {
            return false;
        }
        dispatch(command, args);
        // Every command must leave no page pinned (debug builds check it).
        BPTREE_ASSERT(store_->pinned_count() == 0, "a REPL command left a page pinned");
        return true;
    }

   private:
    using Args = std::vector<std::string>;

    void dispatch(const std::string& command, const Args& args) {
        if (command == "help") {
            std::cout << kHelp;
        } else if (command == "insert") {
            insert(args);
        } else if (command == "get") {
            get(args);
        } else if (command == "del") {
            del(args);
        } else if (command == "scan" || command == "rscan") {
            scan(args, command == "rscan");
        } else if (command == "fill") {
            fill(args);
        } else if (command == "stats") {
            std::cout << tree_->stats();
        } else if (command == "validate") {
            tree_->validate();
            std::cout << "ok: " << tree_->size() << " keys, height " << tree_->height() << "\n";
        } else if (command == "dump") {
            dump(args);
        } else if (command == "reset") {
            reset_command(args);
        } else {
            error("unknown command '" + command + "' (try help)");
        }
    }

    static void error(const std::string& what) { std::cout << "error: " << what << "\n"; }

    // The numbers at args[0, n): all present and all numbers, or an error and nullopt.
    static std::optional<std::vector<U64>> numbers(const Args& args, std::size_t n,
                                                   std::string_view usage) {
        if (args.size() < n) {
            error("usage: " + std::string{usage});
            return std::nullopt;
        }
        std::vector<U64> out;
        for (std::size_t i = 0; i < n; ++i) {
            const auto value = parse_u64(args.at(i));
            if (!value) {
                error("'" + args.at(i) + "' is not a number (keys and values are 0 to 2^64 - 1)");
                return std::nullopt;
            }
            out.push_back(*value);
        }
        return out;
    }

    void insert(const Args& args) {
        if (const auto n = numbers(args, 2, "insert k v")) {
            std::cout << (tree_->insert(n->at(0), n->at(1)) ? "inserted" : "exists, kept") << "\n";
        }
    }

    void get(const Args& args) const {
        if (const auto n = numbers(args, 1, "get k")) {
            const auto value = tree_->get(n->at(0));
            if (value) {
                std::cout << *value << "\n";
            } else {
                std::cout << "not found\n";
            }
        }
    }

    void del(const Args& args) {
        if (const auto n = numbers(args, 1, "del k")) {
            std::cout << (tree_->erase(n->at(0)) ? "erased" : "not found") << "\n";
        }
    }

    void scan(const Args& args, bool reverse) const {
        const auto n = numbers(args, 2, reverse ? "rscan lo hi [n]" : "scan lo hi [n]");
        if (!n) {
            return;
        }
        const U64 lo = n->at(0);
        const U64 hi = n->at(1);
        if (hi < lo) {
            error("scan needs lo <= hi");
            return;
        }
        std::size_t limit = kDefaultScanLimit;
        if (args.size() > 2) {
            const auto l = numbers({args.at(2)}, 1, "scan lo hi [n]");
            if (!l) {
                return;
            }
            limit = static_cast<std::size_t>(l->at(0));
        }
        print_scan(ScanRequest{.lo = lo, .hi = hi, .limit = limit, .reverse = reverse});
    }

    // A struct, so lo and hi can't be swapped by mistake.
    struct ScanRequest {
        U64 lo;
        U64 hi;
        std::size_t limit;
        bool reverse;
    };

    // Forward: the range view. Reverse: two iterators (the range has a sentinel, so it is not
    // a common range and can't be reversed; see range.hpp), walked backwards with --.
    void print_scan(const ScanRequest& r) const {
        std::size_t shown = 0;
        std::size_t total = 0;
        const auto show = [&](U64 k, U64 v) {
            if (shown < r.limit) {
                std::cout << k << " " << v << "\n";
                ++shown;
            }
            ++total;
        };
        if (!r.reverse) {
            for (const auto& [k, v] : tree_->range(r.lo, r.hi)) {
                show(k, v);
            }
        } else {
            const auto first = tree_->lower_bound(r.lo);
            for (auto it = tree_->lower_bound(r.hi); it != first;) {
                --it;
                show(it.key(), it.value());
            }
        }
        if (total > shown) {
            std::cout << "... " << total - shown << " more\n";
        }
        std::cout << "(" << total << " keys)\n";
    }

    void fill(const Args& args) {
        const auto n = numbers(args, 1, "fill n asc|desc|rand");
        if (!n) {
            return;
        }
        const std::string order = args.size() > 1 ? args.at(1) : "";
        if (order != "asc" && order != "desc" && order != "rand") {
            error("usage: fill n asc|desc|rand");
            return;
        }
        std::size_t inserted = 0;
        for (U64 i = 0; i < n->at(0); ++i) {
            if (tree_->insert(next_fill_key(order), 0)) {
                ++inserted;
            }
        }
        std::cout << "inserted " << inserted << ", " << tree_->size() << " keys, height "
                  << tree_->height() << "\n";
    }

    // asc: one past the largest key, desc: one below the smallest, rand: anything.
    U64 next_fill_key(const std::string& order) {
        if (order == "rand") {
            return rng_() % kRandomRange;
        }
        if (tree_->empty()) {
            return order == "asc" ? 0 : kDescendingStart;
        }
        if (order == "asc") {
            const U64 largest = (--tree_->end()).key();
            // At the largest U64 the insert fails and is not counted (largest + 1 would wrap
            // around to 0 and insert before the smallest key).
            return largest == std::numeric_limits<U64>::max() ? largest : largest + 1;
        }
        const U64 smallest = tree_->begin().key();
        return smallest == 0 ? 0 : smallest - 1;  // at 0 the insert fails and is not counted
    }

    void dump(const Args& args) const {
        if (args.empty()) {
            bptree::write_dot(*store_, *tree_, std::cout);
            return;
        }
        std::ofstream file{args.front()};
        if (!file) {
            error("cannot write " + args.front());
            return;
        }
        bptree::write_dot(*store_, *tree_, file);
        std::cout << "wrote " << args.front() << " (dot -Tsvg " << args.front()
                  << " -o tree.svg)\n";
    }

    void reset_command(const Args& args) {
        auto split = bptree::SplitPolicy::Half;
        auto merge = bptree::MergePolicy::Eager;
        for (const std::string& arg : args) {
            if (arg == "half" || arg == "append") {
                split = arg == "half" ? bptree::SplitPolicy::Half
                                      : bptree::SplitPolicy::RightmostAppend;
            } else if (arg == "eager" || arg == "lazy") {
                merge = arg == "eager" ? bptree::MergePolicy::Eager
                                       : bptree::MergePolicy::OnlyWhenEmpty;
            } else {
                error("usage: reset [half|append] [eager|lazy]");
                return;
            }
        }
        reset(split, merge);
        std::cout << "empty tree, split "
                  << (split == bptree::SplitPolicy::Half ? "half" : "append") << ", merge "
                  << (merge == bptree::MergePolicy::Eager ? "eager" : "lazy") << "\n";
    }

    void reset(bptree::SplitPolicy split, bptree::MergePolicy merge) {
        tree_.reset();  // the tree refers to the store: let it go first
        store_ = std::make_unique<Store>(1);
        tree_ = std::make_unique<Tree>(Tree::create(*store_, merge, split));
    }

    // Both on the heap: the store must never move, and reset() replaces both. Never null
    // after the constructor.
    std::unique_ptr<Store> store_;
    std::unique_ptr<Tree> tree_;
    std::mt19937_64 rng_{42};
};

}  // namespace

// No prompt: the output stays clean when a script is piped in.
int main() {
    Repl repl;
    for (std::string line; std::getline(std::cin, line);) {
        if (!repl.run(line)) {
            break;
        }
    }
    return 0;
}
