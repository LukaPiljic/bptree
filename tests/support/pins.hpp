//
// Created by luka-piljic on 16/12/2026.
//
#pragma once

// Test helper: after any public tree call returns, and after every iterator is gone, no page
// may still be fixed. A leaked pin changes no answer, so only an explicit check finds it; in
// a buffer pool it is a frame that can never be evicted. Called after the operations under test
// in the unit tests, and after every operation in the property tests.

#include <gtest/gtest.h>

#include <bptree/common/types.hpp>
#include <cstddef>
#include <source_location>
#include <sstream>

namespace bptree::test {

// Fails (non-fatally, at the caller's line) with the list of pages that are still pinned and
// their pin counts. A list says far more than a count: the page number usually names the
// leaf or the meta page that was not let go.
template <typename Store>
void expect_no_pins(const Store& store,
                    const std::source_location where = std::source_location::current()) {
    if (store.pinned_count() == 0) {
        return;
    }
    std::ostringstream pages;
    for (const PageId id : store.pinned_pages()) {
        pages << " page " << id.page_number() << " (pins " << store.pin_count(id) << ")";
    }
    ADD_FAILURE_AT(where.file_name(), static_cast<int>(where.line()))
        << store.pinned_count() << " page(s) still pinned:" << pages.str();
}

}  // namespace bptree::test
