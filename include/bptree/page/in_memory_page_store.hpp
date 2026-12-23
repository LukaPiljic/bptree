//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <bptree/common/assert.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page.hpp>
#include <bptree/page/page_guard.hpp>
#include <bptree/page/page_store.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace bptree {

template <std::size_t PageSize>
class InMemoryPageStore {
   public:
    static constexpr std::size_t kPageSize = PageSize;
    using PageType = Page<PageSize>;
    using Guard = PageGuard<InMemoryPageStore>;

    explicit InMemoryPageStore(std::uint16_t segment) noexcept : segment_{segment} {}

    // Guards point back to the store, so the store must never move or be copied.
    InMemoryPageStore(const InMemoryPageStore&) = delete;
    InMemoryPageStore& operator=(const InMemoryPageStore&) = delete;
    InMemoryPageStore(InMemoryPageStore&&) = delete;
    InMemoryPageStore& operator=(InMemoryPageStore&&) = delete;
    ~InMemoryPageStore() = default;

    // Fixes an existing page: its pin count goes up until the guard dies.
    [[nodiscard]] Guard fix(PageId id, Mode mode) {
        Slot& slot = this->slot(id);
        if (slot.pins++ == 0) {
            ++pinned_pages_;
        }
        return Guard{*this, id, *slot.page, mode};
    }

    // Hands out a zero-filled page, already fixed in Write mode. Reuses freed IDs first.
    [[nodiscard]] Guard allocate() {
        std::uint64_t number = 0;
        if (!free_list_.empty()) {
            number = free_list_.back();
            free_list_.pop_back();
        } else {
            number = slots_.size();
            BPTREE_ASSERT(number <= kMaxPageNumber, "segment is full");
            slots_.push_back(Slot{std::make_unique<PageType>(), false, 0, false});
        }
        // number < slots_.size() here, so it fits a size_t even where that is 32 bits (wasm32).
        Slot& slot = slots_[static_cast<std::size_t>(number)];
        slot.page->bytes.fill(std::byte{0});
        slot.allocated = true;
        slot.pins = 1;
        ++pinned_pages_;  // a page on the free list has no pins, so this is a 0 -> 1 step
        return Guard{*this, PageId::make(segment_, number), *slot.page, Mode::Write};
    }

    // TOOLS ONLY (tools/viz): the bytes of an allocated page, read-only, WITHOUT fixing it.
    // It skips the guard and the pin count on purpose: a visualizer snapshot is taken from
    // inside a trace event, while the tree still holds Write guards on the pages it is
    // changing, and it must not change the pin accounting the tests check. The tree itself
    // never calls this; a buffer manager could not offer it (an unfixed page may be evicted).
    [[nodiscard]] std::span<const std::byte, PageSize> peek(PageId id) const {
        return std::span<const std::byte, PageSize>{slot(id).page->bytes};  // asserts allocated
    }

    void free(PageId id) {
        Slot& slot = this->slot(id);
        BPTREE_ASSERT(slot.pins == 0, "free of a page that is still pinned");
        slot.allocated = false;
        slot.dirty = false;
        free_list_.push_back(id.page_number());
    }

    // Inspection helpers (mainly for tests).
    [[nodiscard]] std::uint32_t pin_count(PageId id) const { return slot(id).pins; }

    // Pin accounting: the number of pages that are fixed right now (pin count > 0),
    // not the sum of all pins. After a public tree call returns this must be 0: a page that
    // stays pinned is, in a buffer pool, a frame that can never be evicted. Kept as a running
    // count so tests can check it after every operation in O(1). Not part of PageStoreFor:
    // the tree never asks, only tests, the REPL and tools do. A buffer manager with the
    // same two functions can run the same tests.
    [[nodiscard]] std::size_t pinned_count() const noexcept { return pinned_pages_; }

    // The pages behind pinned_count(), in page number order. O(pages): for failure messages.
    [[nodiscard]] std::vector<PageId> pinned_pages() const {
        std::vector<PageId> pinned;
        for (std::size_t number = 0; number < slots_.size(); ++number) {
            if (slots_[number].pins > 0) {
                pinned.push_back(PageId::make(segment_, number));
            }
        }
        return pinned;
    }
    [[nodiscard]] bool is_dirty(PageId id) const { return slot(id).dirty; }
    [[nodiscard]] std::size_t page_count() const noexcept { return slots_.size(); }

    // Pages handed out and not given back with free(): what a tree's page accounting compares
    // against (BTree::validate()).
    [[nodiscard]] std::size_t allocated_page_count() const noexcept {
        return slots_.size() - free_list_.size();
    }

    [[nodiscard]] std::uint16_t segment() const noexcept { return segment_; }

   private:
    friend Guard;  // the guard calls unfix()

    // Bookkeeping for one page. The index in slots_ is the page number.
    struct Slot {
        std::unique_ptr<PageType> page;  // the page memory never moves, even when slots_ grows
        bool allocated = false;
        std::uint32_t pins = 0;
        bool dirty = false;  // unused now, needed once pages are written back to disk
    };

    // Called by the guard's destructor.
    void unfix(PageId id, Mode mode) noexcept {
        Slot& slot = this->slot(id);
        BPTREE_ASSERT(slot.pins > 0, "unfix without a matching fix");
        if (--slot.pins == 0) {
            --pinned_pages_;
        }
        if (mode == Mode::Write) {
            slot.dirty = true;
        }
    }

    // One checking lookup for const and non-const use. Every precondition is asserted here.
    static auto& slot_of(auto& self, PageId id) {
        BPTREE_ASSERT(id.valid(), "invalid PageId");
        BPTREE_ASSERT(id.segment() == self.segment_, "PageId belongs to another segment");
        BPTREE_ASSERT(id.page_number() < self.slots_.size(), "PageId out of range");
        auto& slot =
            self.slots_[static_cast<std::size_t>(id.page_number())];  // < size(), see above
        BPTREE_ASSERT(slot.allocated, "page is not allocated (freed or never allocated)");
        return slot;
    }

    [[nodiscard]] Slot& slot(PageId id) { return slot_of(*this, id); }
    [[nodiscard]] const Slot& slot(PageId id) const { return slot_of(*this, id); }

    std::uint16_t segment_;
    std::vector<Slot> slots_;
    std::vector<std::uint64_t> free_list_;  // page numbers ready for reuse
    std::size_t pinned_pages_ = 0;          // slots with pins > 0, see pinned_count()
};

static_assert(PageStoreFor<InMemoryPageStore<4096>, 4096>);
static_assert(PageStoreFor<InMemoryPageStore<128>, 128>);
static_assert(!PageStoreFor<InMemoryPageStore<4096>, 8192>);
}  // namespace bptree
