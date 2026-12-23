include(GoogleTest)

add_executable(bptree_unit_tests
        unit/smoke_test.cpp
        unit/types_test.cpp
        unit/assert_test.cpp
        unit/page_test.cpp
        unit/page_guard_test.cpp
        unit/in_memory_page_store_test.cpp
        unit/concepts_test.cpp
        unit/node_test.cpp
        unit/node_view_test.cpp
        unit/node_search_test.cpp
        unit/meta_test.cpp
        unit/btree_test.cpp
        unit/btree_lookup_test.cpp
        unit/btree_insert_test.cpp
        unit/hand_built_tree.hpp
        unit/btree_validate_test.cpp
        unit/btree_split_test.cpp
        unit/btree_inner_split_test.cpp
        unit/btree_dot_test.cpp
        unit/btree_freelist_test.cpp
        unit/btree_erase_test.cpp
        unit/tree_builder.hpp
        unit/btree_rebalance_test.cpp
        unit/btree_policy_test.cpp
        unit/btree_iterator_test.cpp
        unit/btree_bounds_test.cpp
        unit/btree_range_test.cpp
        unit/btree_scan_test.cpp
        unit/btree_stats_test.cpp
        unit/btree_split_policy_test.cpp
        unit/btree_trace_test.cpp
        unit/viz_snapshot_test.cpp
        unit/viz_session_test.cpp)

# tests/ itself, so unit tests can include the shared helpers as "support/...".
target_include_directories(bptree_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# tools/, so the visualizer tests can include "viz/..." (header-only, no Emscripten).
target_include_directories(bptree_unit_tests PRIVATE ${PROJECT_SOURCE_DIR}/tools)

target_link_libraries(bptree_unit_tests PRIVATE
        bptree::btree
        bptree_warnings
        GTest::gtest_main)

gtest_discover_tests(bptree_unit_tests)

add_subdirectory(property)