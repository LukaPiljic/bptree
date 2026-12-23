//
// Created by luka-piljic on 17/12/2026.
//

#pragma once

// The one root walk shared by the tools that draw a tree (btree_dot, tools/viz): every page
// reachable from a page through child pointers, level by level from the top, left to right.
//
// It goes by each page's own type byte, not by the tree height, and skips pages that are
// neither leaf nor inner node. Tools take snapshots in the middle of an operation (from a
// trace event), when a parent may still point at a page that was just freed; a walk that
// trusted the height would assert on that page. On a valid tree it visits exactly the tree.

#include <bptree/btree/concepts.hpp>
#include <bptree/btree/node_view.hpp>
#include <bptree/common/types.hpp>
#include <bptree/page/page.hpp>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace bptree {

// with_page(id, use) must call use(std::span<const std::byte, PageSize>) with the page's bytes
// (fixing it, or peeking at it); visit(id, bytes) is called once per leaf or inner page, from
// inside that call, so the bytes are valid only during visit.
template <FixedSizeKey Key, std::size_t PageSize, typename WithPage, typename Visit>
void for_each_reachable_page(PageId root, const WithPage& with_page, const Visit& visit) {
    std::vector<PageId> level{root};
    while (!level.empty()) {
        std::vector<PageId> below;
        for (const PageId id : level) {
            with_page(id, [&](std::span<const std::byte, PageSize> bytes) {
                const PageType type = detail::page_type_of<PageSize>(bytes);
                if (type == PageType::Inner) {
                    const auto* inner = as_inner<Key>(bytes);
                    for (std::size_t i = 0; i <= inner->header.count; ++i) {
                        below.push_back(inner->children.at(i));
                    }
                } else if (type != PageType::Leaf) {
                    return;  // a page freed mid-operation: not part of the tree any more
                }
                visit(id, bytes);
            });
        }
        level = std::move(below);
    }
}

}  // namespace bptree
