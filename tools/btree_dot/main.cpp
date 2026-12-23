//
// Created by luka-piljic on 15/12/2026.
//

// btree_dot: builds a tree, optionally erases some keys, and prints it as Graphviz.
//
//   btree_dot <keys> <asc|desc|random> <128|256> [seed] [erase=<list>]
//   btree_dot 20 asc 128 > tree.dot && dot -Tsvg tree.dot -o tree.svg
//   btree_dot 7 asc 128 erase=10 | dot -Tsvg -o after.svg
//
// Keys are 10, 20, ..., 10 * <keys> (gaps leave room to reason about inserts in between),
// inserted in the given order; the value of key k is k. <list> is comma separated keys or
// inclusive ranges, erased left to right after all inserts: erase=10,40-70 erases 10, 40,
// 50, 60, 70. Erasing a key that isn't in the tree is allowed and does nothing.

#include <algorithm>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/dot.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iostream>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

std::optional<std::uint64_t> parse(std::string_view text) {
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

// A drawing of more keys than this is unreadable; the cap also keeps a mistyped count or
// erase range from allocating without bound.
constexpr std::uint64_t kMaxKeys = 1'000'000;

// "10,40-70" -> 10, 40, 50, 60, 70 (ranges step by 10, like the inserted keys).
std::optional<std::vector<std::uint64_t>> parse_erase_list(std::string_view text) {
    constexpr std::uint64_t kStep = 10;
    std::vector<std::uint64_t> keys;
    while (!text.empty()) {
        const std::size_t comma = text.find(',');
        const std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);

        const std::size_t dash = item.find('-');
        const std::optional<std::uint64_t> first = parse(item.substr(0, dash));
        const std::optional<std::uint64_t> last =
            dash == std::string_view::npos ? first : parse(item.substr(dash + 1));
        if (!first || !last || *first > *last || (*last - *first) / kStep >= kMaxKeys) {
            return std::nullopt;
        }
        // Stops before k + kStep could pass the largest number and wrap around to 0.
        for (std::uint64_t k = *first;; k += kStep) {
            keys.push_back(k);
            if (*last - k < kStep) {
                break;
            }
        }
    }
    return keys;
}

// The optional arguments after the page size: a seed, an erase list, or both (in any order).
struct Options {
    std::uint64_t seed = 42;
    std::vector<std::uint64_t> erase;
};

template <std::size_t PageSize>
void build_and_print(const std::vector<std::uint64_t>& keys, const Options& options) {
    using Tree = bptree::BTree<std::uint64_t, std::uint64_t, std::less<>, PageSize>;
    bptree::InMemoryPageStore<PageSize> store{1};
    Tree tree = Tree::create(store);
    for (const std::uint64_t k : keys) {
        (void)tree.insert(k, k);
    }
    for (const std::uint64_t k : options.erase) {
        (void)tree.erase(k);
    }
    tree.validate();
    bptree::write_dot(store, tree, std::cout);
}

int usage() {
    std::cerr << "usage: btree_dot <keys> <asc|desc|random> <128|256> [seed] [erase=<list>]\n"
                 "       <keys>: at most 1000000\n"
                 "       <list>: comma separated keys or ranges, e.g. erase=10,40-70\n";
    return 2;
}

std::optional<Options> parse_options(std::span<char*> rest) {
    constexpr std::string_view kErasePrefix = "erase=";
    Options options;
    for (const char* arg : rest) {
        const std::string_view text{arg};
        if (text.starts_with(kErasePrefix)) {
            auto erase = parse_erase_list(text.substr(kErasePrefix.size()));
            if (!erase) {
                return std::nullopt;
            }
            options.erase = std::move(*erase);
        } else if (const auto seed = parse(text)) {
            options.seed = *seed;
        } else {
            return std::nullopt;
        }
    }
    return options;
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    if (args.size() < 4 || args.size() > 6) {
        return usage();
    }
    const std::optional<std::uint64_t> count = parse(args[1]);
    const std::string_view order{args[2]};
    const std::optional<std::uint64_t> page_size = parse(args[3]);
    const std::optional<Options> options = parse_options(args.subspan(4));
    if (!count || *count > kMaxKeys || !page_size || !options ||
        (order != "asc" && order != "desc" && order != "random")) {
        return usage();
    }

    std::vector<std::uint64_t> keys(*count);
    std::iota(keys.begin(), keys.end(), std::uint64_t{1});
    std::ranges::transform(keys, keys.begin(), [](std::uint64_t k) { return k * 10; });
    if (order == "desc") {
        std::ranges::reverse(keys);
    } else if (order == "random") {
        std::mt19937_64 rng{options->seed};
        std::ranges::shuffle(keys, rng);
    }

    // The page size is a template parameter, so each supported size is its own instantiation.
    switch (*page_size) {
        case 128:
            build_and_print<128>(keys, *options);
            return 0;
        case 256:
            build_and_print<256>(keys, *options);
            return 0;
        default:
            return usage();
    }
}
