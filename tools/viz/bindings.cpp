//
// Created by luka-piljic on 17/12/2026.
//

// The JavaScript face of viz::Session (embind). Thin on purpose: every function returns a JSON
// string, so JavaScript does one JSON.parse and embind needs no value types. All tree logic is
// in session.hpp and tested natively; this file only checks what arrives from JavaScript.
//
//   const viz = await createBptreeViz();
//   const s = new viz.Session(128, "eager");   // or "lazy" (MergePolicy::OnlyWhenEmpty)
//   JSON.parse(s.insert(7)); JSON.parse(s.erase(7)); JSON.parse(s.state());
//   s.reset(256, "lazy");
//   s.delete();                                 // every embind object must be freed

#include <emscripten/bind.h>

#include <bptree/btree/merge_policy.hpp>
#include <cmath>
#include <cstdint>
#include <string>
#include <viz/json_writer.hpp>
#include <viz/session.hpp>

namespace {

using bptree::viz::Config;
using bptree::viz::OpResult;
using bptree::viz::Outcome;

Config make_config(int page_size, const std::string& policy) {
    Config config;
    config.page_size = page_size == 256 ? 256 : 128;
    config.policy = (policy == "lazy" || policy == "only_when_empty")
                        ? bptree::MergePolicy::OnlyWhenEmpty
                        : bptree::MergePolicy::Eager;
    return config;
}

// Numbers arrive as doubles. Only whole numbers in [0, kMaxKey] become keys; anything else
// (negative, fractional, NaN, huge) is rejected before it is cast.
bool is_key(double x) {
    return std::isfinite(x) && x >= 0.0 && x <= static_cast<double>(bptree::viz::kMaxKey) &&
           std::floor(x) == x;
}

class JsSession {
   public:
    JsSession(int page_size, const std::string& policy)
        : session_{make_config(page_size, policy)} {}

    std::string insert(double key) {
        if (!is_key(key)) {
            return rejected();
        }
        return bptree::viz::to_json(session_.insert(static_cast<std::uint64_t>(key)));
    }

    std::string erase(double key) {
        if (!is_key(key)) {
            return rejected();
        }
        return bptree::viz::to_json(session_.erase(static_cast<std::uint64_t>(key)));
    }

    std::string state() const { return bptree::viz::to_json(session_.state()); }

    void reset(int page_size, const std::string& policy) {
        session_.reset(make_config(page_size, policy));
    }

   private:
    std::string rejected() const {
        OpResult result;
        result.outcome = Outcome::Rejected;
        result.final_tree = session_.state();
        result.valid = true;
        return bptree::viz::to_json(result);
    }

    bptree::viz::Session session_;
};

}  // namespace

EMSCRIPTEN_BINDINGS(bptree_viz) {
    emscripten::class_<JsSession>("Session")
        .constructor<int, const std::string&>()
        .function("insert", &JsSession::insert)
        .function("erase", &JsSession::erase)
        .function("state", &JsSession::state)
        .function("reset", &JsSession::reset);
}
