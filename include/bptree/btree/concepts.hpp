//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <type_traits>

namespace bptree {

// A value that may live inside a page: copying its bytes (memcpy) copies the value.
// Trivially copyable means no user-provided copy/move/destructor and no virtual functions.
// A raw pointer is trivially copyable too, but it is meaningless once the page is written to
// disk and read back, so it is rejected explicitly.
// Limit: a struct that CONTAINS a pointer (or a std::string_view) still passes. The compiler
// can't see "this member is an address", so document it, and don't store such types.
template <typename T>
concept FixedSizeValue = std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>;

// Keys are values with one more job: being ordered. Ordering is not a property of the type
// but of a comparator, so it is checked separately on the BTree template with
// std::strict_weak_order<Compare, Key, Key>.
template <typename T>
concept FixedSizeKey = FixedSizeValue<T>;

}  // namespace bptree