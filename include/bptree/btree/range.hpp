//
// Created by luka-piljic on 16/12/2026.
//

#pragma once

#include <bptree/common/assert.hpp>

namespace bptree {

// The end of tree.range(lo, hi): not a second iterator but the bound hi itself.
//
// The view returned by range() owns its begin iterator, so it keeps one leaf pinned for as
// long as it lives: the same rules as for an iterator apply (iterator.hpp), and a view must
// be gone before the tree is modified. An iterator
// equals the sentinel once it reached end() or a key that is not less than hi, so the range
// is the half-open [lo, hi).
//
// Why not subrange(lower_bound(lo), lower_bound(hi)): that end iterator would pin one more
// leaf for the whole scan and cost a second descent. The sentinel pins nothing and costs no
// descent. (The view still keeps its begin iterator, and a range-for runs on a copy of it, so
// a loop holds two pins: the first leaf's and the current one. scan() holds one.)
// The price: begin and end have different types, so the range is not a common_range and
// std::views::reverse does not apply to it. A reverse partial scan builds the two-iterator
// subrange explicitly and accepts the second pin (see docs/03-iterators.md).
//
// The sentinel holds hi alone and compares with the comparator of the iterator's tree. A copy
// of the comparator in the sentinel would need a default constructor (std::sentinel_for needs
// std::semiregular), which a stateful comparator or a capturing lambda does not have.
template <typename Tree>
class RangeSentinel {
    using Key = typename Tree::key_type;
    using Iterator = typename Tree::iterator;

   public:
    RangeSentinel() = default;  // std::sentinel_for needs std::semiregular
    explicit RangeSentinel(const Key& hi) : hi_{hi} {}

    [[nodiscard]] const Key& bound() const noexcept { return hi_; }

    // it.key() reads the key alone: the hi comparison never builds the (key, value) pair.
    [[nodiscard]] friend bool operator==(const Iterator& it, const RangeSentinel& s) {
        return it.is_end() || !it.tree_->key_comp()(it.key(), s.hi_);
    }

   private:
    Key hi_{};
};

}  // namespace bptree
