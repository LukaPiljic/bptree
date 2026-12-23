//
// Created by luka-piljic on 13/12/2026.
//

#include <gtest/gtest.h>

#include <array>
#include <bptree/btree/concepts.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

using bptree::FixedSizeKey;
using bptree::FixedSizeValue;

struct TwoInts {
    std::uint32_t a;
    std::uint32_t b;
};
struct HasVirtual {
    HasVirtual() = default;
    HasVirtual(const HasVirtual&) = default;
    HasVirtual(HasVirtual&&) = default;
    HasVirtual& operator=(const HasVirtual&) = default;
    HasVirtual& operator=(HasVirtual&&) = default;
    virtual ~HasVirtual() = default;
    int x = 0;
};
struct HasUserCopy {
    HasUserCopy() = default;
    // The user-provided copy is the point of this type: it makes the type non-trivial.
    // NOLINTNEXTLINE(modernize-use-equals-default)
    HasUserCopy(const HasUserCopy& other) : x{other.x} {}
    HasUserCopy(HasUserCopy&&) = default;
    HasUserCopy& operator=(const HasUserCopy&) = default;
    HasUserCopy& operator=(HasUserCopy&&) = default;
    ~HasUserCopy() = default;
    int x = 0;
};

// Accepted
static_assert(FixedSizeValue<std::uint64_t>);
static_assert(FixedSizeValue<std::int32_t>);
static_assert(FixedSizeValue<double>);
static_assert(FixedSizeValue<std::array<char, 16>>);
static_assert(FixedSizeValue<TwoInts>);
static_assert(FixedSizeKey<std::uint64_t>);
static_assert(FixedSizeKey<std::array<char, 16>>);

// Rejected
static_assert(!FixedSizeValue<std::string>);
static_assert(!FixedSizeValue<std::vector<int>>);
static_assert(!FixedSizeValue<std::unique_ptr<int>>);
static_assert(!FixedSizeValue<HasVirtual>);
static_assert(!FixedSizeValue<HasUserCopy>);
static_assert(!FixedSizeValue<int*>);
static_assert(!FixedSizeKey<std::string>);

TEST(Concepts, CompileTimeChecksPass) { SUCCEED(); }  // the real checks are the static_asserts

}  // namespace