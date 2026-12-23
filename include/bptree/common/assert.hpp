//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <cstdio>
#include <cstdlib>
#include <source_location>

namespace bptree::detail {

// tells the compiler, nothing gets returned, because it ends with abort()
[[noreturn]] inline void assert_fail(

    const char* condition, const char* message,

    // the file and line where BPTREE_ASSERT was called
    std::source_location where = std::source_location::current()) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): no allocation allowed on the abort path
    std::fprintf(stderr, "%s:%u: assertion failed: (%s) -- %s\n", where.file_name(),

                 static_cast<unsigned>(where.line()), condition, message);

    std::abort();
}

}  // namespace bptree::detail

// A macro is required here: #cond stringifies the expression, and in release the condition must
// not be evaluated at all (a function would evaluate its argument).
#ifdef NDEBUG
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define BPTREE_ASSERT(cond, msg) static_cast<void>(sizeof(cond))

#else
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define BPTREE_ASSERT(cond, msg) \
    ((cond) ? static_cast<void>(0) : ::bptree::detail::assert_fail(#cond, (msg)))
#endif
