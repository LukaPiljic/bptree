//
// Created by luka-piljic on 17/12/2026.
//

#pragma once

// viz::Session: one operation in, a list of steps out. It owns a store, a tree and a recording
// observer, runs one insert or erase, and returns every structural step with a snapshot of
// the pages after it. This is the whole API the browser sees (through bindings.cpp), and it is
// plain C++, tested natively.
//
// Runtime page size, compile-time tree: the page size is a template parameter of the tree, so
// the session holds a std::variant of the two concrete trees and dispatches with std::visit.
// Every alternative is one more instantiation of the whole tree (more wasm), so there are only
// two. The merge policy is a runtime field of the meta page already and needs no variant.

#include <array>
#include <bptree/btree/btree.hpp>
#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/meta.hpp>
#include <bptree/btree/split_policy.hpp>
#include <bptree/btree/trace.hpp>
#include <bptree/common/assert.hpp>
#include <bptree/page/in_memory_page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <viz/json_writer.hpp>
#include <viz/snapshot.hpp>

namespace bptree::viz {

inline constexpr std::uint64_t kMaxKey = 9999;  // keys are 0..9999: short to draw, exact in JS
inline constexpr std::uint64_t kMaxKeys = 300;  // a tree a browser draws without scrolling forever

struct Config {
    std::size_t page_size = 128;  // 128 or 256
    MergePolicy policy = MergePolicy::Eager;
};

enum class Outcome : std::uint8_t { Inserted, Updated, Duplicate, Erased, Absent, Rejected };

[[nodiscard]] constexpr std::string_view to_string(Outcome outcome) noexcept {
    switch (outcome) {
        case Outcome::Inserted:
            return "Inserted";
        case Outcome::Updated:
            return "Updated";
        case Outcome::Duplicate:
            return "Duplicate";
        case Outcome::Erased:
            return "Erased";
        case Outcome::Absent:
            return "Absent";
        case Outcome::Rejected:
            return "Rejected";
    }
    return "Unknown";
}

// One trace event and the pages after it. Page ids are page numbers (see snapshot.hpp).
struct Step {
    TraceKind kind = TraceKind::Descend;
    std::uint64_t page = 0;
    std::optional<std::uint64_t> other;
    std::optional<std::uint64_t> key;
    Snapshot tree;
};

struct OpResult {
    Outcome outcome = Outcome::Rejected;
    std::vector<Step> steps;  // empty for Duplicate, Absent and Rejected
    Snapshot final_tree;
    bool valid = false;  // validate() passed after the operation
};

namespace detail {

using U64 = std::uint64_t;

template <std::size_t PageSize>
struct Instance;

// The tree's observer. It only points at heap state (the Instance), never into the Session or
// the variant, because the tree and its observer are moved around when they are created.
template <std::size_t PageSize>
struct Recorder {
    Instance<PageSize>* instance = nullptr;

    void on_event(const TraceEvent<U64>& e) { instance->record(e); }
};

template <std::size_t PageSize>
struct Instance {
    using Store = InMemoryPageStore<PageSize>;
    using Tree = BTree<U64, U64, std::less<>, PageSize, Store, Recorder<PageSize>>;
    static constexpr std::uint16_t kSegment = 1;

    explicit Instance(MergePolicy policy)
        : tree{Tree::create(store, policy, SplitPolicy::Half, {}, Recorder<PageSize>{this})} {}

    // Store first: the tree points into it, so it must be constructed before and destroyed
    // after the tree. Neither moves: the Instance lives on the heap.
    Store store{kSegment};
    std::vector<Step> steps;  // filled by the observer during one operation
    Snapshot last;            // the frame a Descend step repeats (nothing changed)
    Tree tree;

    [[nodiscard]] Snapshot snapshot(std::span<const PageId> extra = {}) const {
        return take_snapshot<U64, U64, PageSize>(store, meta_page_id(kSegment), extra);
    }

    void record(const TraceEvent<U64>& e) {
        Step step;
        step.kind = e.kind;
        step.page = e.page.page_number();
        if (e.other.valid()) {
            step.other = e.other.page_number();
        }
        step.key = e.key;
        if (e.kind == TraceKind::Descend) {
            step.tree = last;
        } else {
            // The pages of the step, so a fresh split half shows up before its parent points
            // at it. Not the page a merge is about to free: it still holds the keys that were
            // just moved out of it, and a viewer would see them twice.
            const bool merge = e.kind == TraceKind::MergeLeaves || e.kind == TraceKind::MergeInner;
            const std::array extra{e.page, merge ? PageId::invalid() : e.other};
            step.tree = snapshot(extra);
            last = step.tree;
        }
        steps.push_back(std::move(step));
    }

    // Runs one operation and packs its steps. `op` returns the outcome; Duplicate and Absent
    // keep no steps (the Descend events of a no-op are not worth a story).
    template <typename Op>
    OpResult run(Op&& op) {
        steps.clear();
        last = snapshot();
        OpResult result;
        result.outcome = std::forward<Op>(op)(tree);
        if (result.outcome == Outcome::Inserted || result.outcome == Outcome::Erased ||
            result.outcome == Outcome::Updated) {
            result.steps = std::move(steps);
        }
        steps.clear();
        result.final_tree = snapshot();
        result.valid = check();
        return result;
    }

    // validate() asserts, so a broken tree never returns from it: true means it passed. The
    // wasm build keeps assertions on (tools/viz/CMakeLists.txt), so there an invalid tree
    // aborts the module and the page reports it.
    [[nodiscard]] bool check() const {
        tree.validate();
        return true;
    }
};

}  // namespace detail

class Session {
   public:
    explicit Session(Config config) { reset(config); }

    // Inserts key with value = key (only keys are drawn).
    OpResult insert(std::uint64_t key) {
        return std::visit(
            [key](auto& instance) {
                if (key > kMaxKey ||
                    (!instance->tree.contains(key) && instance->tree.size() >= kMaxKeys)) {
                    return rejected(*instance);
                }
                return instance->run([key](auto& tree) {
                    return tree.insert(key, key) ? Outcome::Inserted : Outcome::Duplicate;
                });
            },
            impl_);
    }

    OpResult erase(std::uint64_t key) {
        return std::visit(
            [key](auto& instance) {
                if (key > kMaxKey) {
                    return rejected(*instance);
                }
                return instance->run([key](auto& tree) {
                    return tree.erase(key) ? Outcome::Erased : Outcome::Absent;
                });
            },
            impl_);
    }

    [[nodiscard]] Snapshot state() const {
        return std::visit([](const auto& instance) { return instance->snapshot(); }, impl_);
    }

    [[nodiscard]] const Config& config() const noexcept { return config_; }

    // A fresh, empty tree with the new page size and merge policy.
    void reset(Config config) {
        BPTREE_ASSERT(config.page_size == 128 || config.page_size == 256,
                      "the visualizer supports 128 and 256 byte pages");
        config_ = config;
        if (config.page_size == 256) {
            impl_ = std::make_unique<detail::Instance<256>>(config.policy);
        } else {
            config_.page_size = 128;
            impl_ = std::make_unique<detail::Instance<128>>(config.policy);
        }
    }

   private:
    template <typename Instance>
    static OpResult rejected(const Instance& instance) {
        OpResult result;
        result.outcome = Outcome::Rejected;
        result.final_tree = instance.snapshot();
        result.valid = instance.check();
        return result;
    }

    Config config_;
    std::variant<std::unique_ptr<detail::Instance<128>>, std::unique_ptr<detail::Instance<256>>>
        impl_;
};

// ---- JSON ---------------------------------------------------------------------------------

inline void write_json(JsonWriter& w, const Step& step) {
    w.begin_object();
    w.key("kind").value(bptree::to_string(step.kind));
    w.key("page").value(step.page);
    w.key("other").value(step.other);
    w.key("key").value(step.key);
    w.key("tree");
    write_json(w, step.tree);
    w.end_object();
}

// {"outcome": "...", "steps": [{kind, page, other, key, tree}], "final": {...}, "valid": true}
[[nodiscard]] inline std::string to_json(const OpResult& result) {
    JsonWriter w;
    w.begin_object();
    w.key("outcome").value(to_string(result.outcome));
    w.key("steps").begin_array();
    for (const Step& step : result.steps) {
        write_json(w, step);
    }
    w.end_array();
    w.key("final");
    write_json(w, result.final_tree);
    w.key("valid").value(result.valid);
    w.end_object();
    return w.str();
}

}  // namespace bptree::viz
