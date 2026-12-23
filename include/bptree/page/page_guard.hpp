//
// Created by luka-piljic on 13/12/2026.
//

#pragma once

#include <bptree/common/assert.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace bptree {

enum class Mode : std::uint8_t { Read, Write };

// Move-only RAII (resource Acquisition is initialization) handle for one fixed page.
//
// Calls store.unfix(id, mode) exactly once, when the guard that owns the page is destroyed or
// overwritten. A store must provide:  Store::kPageSize, Store::PageType (= Page<kPageSize>) and a
// noexcept  void unfix(PageId, Mode).  Templated on the store (not virtual) so there is no virtual
// call and a buffer manager can reuse this same guard.
// [[nodiscard]] on the class: `store.fix(id, mode);` without a variable warns, because that
// guard would be destroyed (= unfixed) immediately.

template <typename Store>
class [[nodiscard]] PageGuard {
   public:
    static constexpr std::size_t kPageSize = Store::kPageSize;

    using PageType = typename Store::PageType;

    // An empty guard: holds no page, valid() is false, destroying it unfixes nothing. The same
    // state a moved-from guard is in. Needed by iterators: end() holds an empty guard,
    // and std::forward_iterator requires a default constructor.
    PageGuard() noexcept = default;

    PageGuard(const PageGuard&) = delete;

    PageGuard& operator=(const PageGuard&) = delete;

    PageGuard(PageGuard&& other) noexcept
        : store_{std::exchange(other.store_, nullptr)},
          id_{other.id_},
          page_{std::exchange(other.page_, nullptr)},
          mode_{other.mode_} {}

    PageGuard& operator=(PageGuard&& other) noexcept {
        if (this != &other) {
            release();  // unfix the page we currently own, if any
            store_ = std::exchange(other.store_, nullptr);
            id_ = other.id_;
            page_ = std::exchange(other.page_, nullptr);
            mode_ = other.mode_;
        }
        return *this;
    }

    // deconstructor
    ~PageGuard() { release(); }

    [[nodiscard]] bool valid() const noexcept { return page_ != nullptr; }

    [[nodiscard]] PageId id() const noexcept { return id_; }

    [[nodiscard]] Mode mode() const noexcept { return mode_; }

    [[nodiscard]] std::span<const std::byte, kPageSize> bytes() const noexcept {
        BPTREE_ASSERT(valid(), "access through a moved-from or empty PageGuard");
        return std::span<const std::byte, kPageSize>{page_->bytes};
    }

    [[nodiscard]] std::span<std::byte, kPageSize> writable_bytes() noexcept {
        BPTREE_ASSERT(valid(), "access through a moved-from or empty PageGuard");
        BPTREE_ASSERT(mode_ == Mode::Write, "writable_bytes() needs a guard fixed in Write mode");
        return std::span<std::byte, kPageSize>{page_->bytes};
    }

   private:
    friend Store;  // only the store creates guards that own a page

    PageGuard(Store& store, PageId id, PageType& page, Mode mode) noexcept
        : store_{&store}, id_{id}, page_{&page}, mode_{mode} {}

    void release() noexcept {
        if (page_ != nullptr) {
            store_->unfix(id_, mode_);
            page_ = nullptr;
            store_ = nullptr;
        }
    }

    Store* store_ = nullptr;
    PageId id_;
    PageType* page_ = nullptr;
    Mode mode_ = Mode::Read;
};

}  // namespace bptree