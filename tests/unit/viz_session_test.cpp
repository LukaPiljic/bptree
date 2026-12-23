//
// Created by luka-piljic on 17/12/2026.
//

// viz::Session: the whole browser-facing API, tested natively (and under asan: the snapshot
// vectors are the first heap-heavy code in the project).

#include <gtest/gtest.h>

#include <bptree/btree/merge_policy.hpp>
#include <bptree/btree/trace.hpp>
#include <cstddef>
#include <cstdint>
#include <random>
#include <set>
#include <string>
#include <viz/session.hpp>

namespace {

using bptree::MergePolicy;
using bptree::TraceKind;
using bptree::viz::Config;
using bptree::viz::OpResult;
using bptree::viz::Outcome;
using bptree::viz::Session;
using bptree::viz::Snapshot;

std::uint64_t leaf_keys(const Snapshot& snap) {
    std::uint64_t n = 0;
    for (const auto& page : snap.pages) {
        if (page.level == 0) {
            n += page.keys.size();
        }
    }
    return n;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(VizSession, InsertOneToSevenEndsInNewRoot) {
    Session session{Config{128, MergePolicy::Eager}};
    OpResult last;
    for (std::uint64_t k = 1; k <= 7; ++k) {
        last = session.insert(k);
        ASSERT_EQ(last.outcome, Outcome::Inserted);
        ASSERT_TRUE(last.valid);
    }
    ASSERT_EQ(last.steps.size(), 3U);
    EXPECT_EQ(last.steps.at(0).kind, TraceKind::Descend);
    EXPECT_EQ(last.steps.at(1).kind, TraceKind::LeafSplit);
    EXPECT_EQ(last.steps.at(1).key, 5U);
    EXPECT_EQ(last.steps.back().kind, TraceKind::NewRoot);
    EXPECT_EQ(last.final_tree.height, 2U);
    EXPECT_EQ(last.final_tree.size, 7U);
    // The Descend step shows the tree before the split: one leaf, six keys.
    EXPECT_EQ(leaf_keys(last.steps.at(0).tree), 6U);
    // The LeafSplit step already shows both halves, the right one not yet in any parent.
    const Snapshot& split = last.steps.at(1).tree;
    EXPECT_EQ(split.height, 1U);
    EXPECT_NE(split.find(last.steps.at(1).other.value_or(0)), nullptr);  // 0: the meta page
    EXPECT_EQ(leaf_keys(split), 7U);
}

TEST(VizSession, DuplicateInsertHasNoSteps) {
    Session session{Config{}};
    ASSERT_EQ(session.insert(5).outcome, Outcome::Inserted);
    const OpResult again = session.insert(5);
    EXPECT_EQ(again.outcome, Outcome::Duplicate);
    EXPECT_TRUE(again.steps.empty());
    EXPECT_EQ(again.final_tree.size, 1U);
}

TEST(VizSession, EraseAbsentHasNoSteps) {
    Session session{Config{}};
    ASSERT_EQ(session.insert(5).outcome, Outcome::Inserted);
    const OpResult miss = session.erase(6);
    EXPECT_EQ(miss.outcome, Outcome::Absent);
    EXPECT_TRUE(miss.steps.empty());
    EXPECT_TRUE(miss.valid);
}

TEST(VizSession, KeyAboveMaxIsRejected) {
    Session session{Config{}};
    EXPECT_EQ(session.insert(bptree::viz::kMaxKey).outcome, Outcome::Inserted);
    const OpResult over = session.insert(bptree::viz::kMaxKey + 1);
    EXPECT_EQ(over.outcome, Outcome::Rejected);
    EXPECT_TRUE(over.steps.empty());
    EXPECT_EQ(session.erase(bptree::viz::kMaxKey + 1).outcome, Outcome::Rejected);
    EXPECT_EQ(session.state().size, 1U);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(VizSession, ThreeHundredAndFirstKeyIsRejected) {
    Session session{Config{256, MergePolicy::Eager}};
    for (std::uint64_t k = 0; k < bptree::viz::kMaxKeys; ++k) {
        ASSERT_EQ(session.insert(k * 3).outcome, Outcome::Inserted);
    }
    EXPECT_EQ(session.insert(1).outcome, Outcome::Rejected);
    // A key that is already there is still a duplicate, not a rejection.
    EXPECT_EQ(session.insert(3).outcome, Outcome::Duplicate);
    EXPECT_EQ(session.state().size, bptree::viz::kMaxKeys);
    // Erasing makes room again.
    EXPECT_EQ(session.erase(0).outcome, Outcome::Erased);
    EXPECT_EQ(session.insert(1).outcome, Outcome::Inserted);
}

TEST(VizSession, ResetSwitchesPageSize) {
    Session session{Config{128, MergePolicy::Eager}};
    EXPECT_EQ(session.state().leaf_capacity, 6U);
    EXPECT_EQ(session.state().inner_capacity, 5U);
    ASSERT_EQ(session.insert(1).outcome, Outcome::Inserted);
    session.reset(Config{256, MergePolicy::OnlyWhenEmpty});
    EXPECT_EQ(session.state().leaf_capacity, 14U);
    EXPECT_EQ(session.state().inner_capacity, 13U);
    EXPECT_EQ(session.state().size, 0U);
    EXPECT_EQ(session.config().policy, MergePolicy::OnlyWhenEmpty);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST(VizSession, BorrowOnlyUnderEager) {
    for (const auto policy : {MergePolicy::Eager, MergePolicy::OnlyWhenEmpty}) {
        Session session{Config{128, policy}};
        for (std::uint64_t k = 1; k <= 30; ++k) {
            ASSERT_EQ(session.insert(k).outcome, Outcome::Inserted);
        }
        std::set<TraceKind> seen;
        for (std::uint64_t k = 30; k >= 1; --k) {
            const OpResult r = session.erase(k);
            ASSERT_EQ(r.outcome, Outcome::Erased);
            ASSERT_TRUE(r.valid);
            for (const auto& step : r.steps) {
                seen.insert(step.kind);
            }
        }
        EXPECT_EQ(seen.contains(TraceKind::BorrowFromLeft), policy == MergePolicy::Eager);
        EXPECT_TRUE(seen.contains(TraceKind::MergeLeaves));
        EXPECT_TRUE(seen.contains(TraceKind::RootCollapse));
    }
}

// In every step of an insert of a new key the leaves hold n or n + 1 keys, of an erase n or
// n - 1: a key is never drawn twice or lost on the way (a merged-away page in particular).
class VizSessionKeys : public ::testing::TestWithParam<Config> {};

// NOLINTNEXTLINE(readability-function-cognitive-complexity): gtest macro expansion
TEST_P(VizSessionKeys, KeysAreConservedInEveryStep) {
    Session session{GetParam()};
    std::mt19937_64 rng{99};
    std::uniform_int_distribution<std::uint64_t> key{0, 200};
    std::bernoulli_distribution do_insert{0.6};
    for (int op = 0; op < 2000; ++op) {
        const std::uint64_t n = session.state().size;
        const std::uint64_t k = key(rng);
        const bool inserting = do_insert(rng);
        const OpResult r = inserting ? session.insert(k) : session.erase(k);
        ASSERT_TRUE(r.valid);
        for (const auto& step : r.steps) {
            const std::uint64_t keys = leaf_keys(step.tree);
            if (inserting) {
                ASSERT_TRUE(keys == n || keys == n + 1)
                    << "op " << op << " step " << bptree::to_string(step.kind) << ": " << keys;
            } else {
                ASSERT_TRUE(keys == n || keys + 1 == n)
                    << "op " << op << " step " << bptree::to_string(step.kind) << ": " << keys;
            }
        }
        ASSERT_EQ(leaf_keys(r.final_tree), session.state().size);
    }
}

INSTANTIATE_TEST_SUITE_P(Configs, VizSessionKeys,
                         ::testing::Values(Config{128, MergePolicy::Eager},
                                           Config{128, MergePolicy::OnlyWhenEmpty},
                                           Config{256, MergePolicy::Eager},
                                           Config{256, MergePolicy::OnlyWhenEmpty}));

TEST(VizSession, OpResultJsonShape) {
    Session session{Config{}};
    const std::string json = bptree::viz::to_json(session.insert(4));
    EXPECT_EQ(json,
              R"({"outcome":"Inserted","steps":[)"
              R"({"kind":"Descend","page":1,"other":null,"key":4,"tree":{"root":1,"height":1,)"
              R"("size":0,"leaf_capacity":6,"inner_capacity":5,"pages":[{"id":1,"level":0,)"
              R"("keys":[],"next":null,"prev":null}]}},)"
              R"({"kind":"LeafInsert","page":1,"other":null,"key":4,"tree":{"root":1,)"
              R"("height":1,"size":1,"leaf_capacity":6,"inner_capacity":5,"pages":[{"id":1,)"
              R"("level":0,"keys":[4],"next":null,"prev":null}]}}],)"
              R"("final":{"root":1,"height":1,"size":1,"leaf_capacity":6,"inner_capacity":5,)"
              R"("pages":[{"id":1,"level":0,"keys":[4],"next":null,"prev":null}]},"valid":true})");
}

}  // namespace
