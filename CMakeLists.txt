cmake_minimum_required(VERSION 3.25)
project(bptree VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

option(BPTREE_BUILD_TESTS "Build the unit tests" ON)
option(BPTREE_BUILD_BENCH "Build the benchmarks" OFF)
option(BPTREE_WERROR "Treat compiler warnings as errors" OFF)

option(BPTREE_BUILD_TOOLS "Build the tools (btree_dot, merge_policy_experiment, repl)" ON)
option(BPTREE_BUILD_VIZ "Build the WebAssembly visualizer (needs Emscripten, see the wasm preset)" OFF)

set(BPTREE_SANITIZER "" CACHE STRING "Sanitizers: empty, address,undefined, thread")
set_property(CACHE BPTREE_SANITIZER PROPERTY STRINGS "" "address,undefined" "thread")

add_library(bptree_warnings INTERFACE)

target_compile_options(bptree_warnings INTERFACE
        -Wall -Wextra -Wpedantic
        -Wconversion -Wsign-conversion
        -Wshadow -Wold-style-cast)

if(BPTREE_WERROR)
    target_compile_options(bptree_warnings INTERFACE -Werror)
endif()

if(BPTREE_SANITIZER)
    add_compile_options(
            -fsanitize=${BPTREE_SANITIZER}
            -fno-omit-frame-pointer
            -fno-sanitize-recover=all)
    add_link_options(-fsanitize=${BPTREE_SANITIZER})
endif()

# Layer 0: shared basics (page size, types)
add_library(bptree_common INTERFACE
        include/bptree/common/assert.hpp
        include/bptree/common/config.hpp
        include/bptree/common/types.hpp)
add_library(bptree::common ALIAS bptree_common)
target_compile_features(bptree_common INTERFACE cxx_std_20)
target_include_directories(bptree_common INTERFACE ${PROJECT_SOURCE_DIR}/include)

# Layer 1: pages and node layout
add_library(bptree_page INTERFACE
        include/bptree/page/page.hpp
        include/bptree/page/page_guard.hpp
        include/bptree/page/page_store.hpp
        include/bptree/page/in_memory_page_store.hpp)
add_library(bptree::page ALIAS bptree_page)
target_link_libraries(bptree_page INTERFACE bptree::common)
target_include_directories(bptree_page INTERFACE ${PROJECT_SOURCE_DIR}/include)

# Layer 2: the B+ tree itself
add_library(bptree_btree INTERFACE
        include/bptree/btree/concepts.hpp
        include/bptree/btree/node.hpp
        include/bptree/btree/node_view.hpp
        include/bptree/btree/node_search.hpp
        include/bptree/btree/meta.hpp
        include/bptree/btree/iterator.hpp
        include/bptree/btree/range.hpp
        include/bptree/btree/stats.hpp
        include/bptree/btree/split_policy.hpp
        include/bptree/btree/merge_policy.hpp
        include/bptree/btree/btree.hpp
        include/bptree/btree/dot.hpp
        include/bptree/btree/trace.hpp
        include/bptree/btree/walk.hpp)
add_library(bptree::btree ALIAS bptree_btree)
target_link_libraries(bptree_btree INTERFACE bptree::page)
target_include_directories(bptree_btree INTERFACE ${PROJECT_SOURCE_DIR}/include)

include(cmake/Dependencies.cmake)

enable_testing()

if(BPTREE_BUILD_TESTS AND EXISTS ${PROJECT_SOURCE_DIR}/tests/CMakeLists.txt)
    add_subdirectory(tests)
endif()

if(BPTREE_BUILD_BENCH AND EXISTS ${PROJECT_SOURCE_DIR}/bench/CMakeLists.txt)
    add_subdirectory(bench)
endif()

if(BPTREE_BUILD_TOOLS)
    add_subdirectory(tools/btree_dot)
    add_subdirectory(tools/merge_policy_experiment)
    add_subdirectory(tools/repl)
endif()

if(BPTREE_BUILD_VIZ)
    add_subdirectory(tools/viz)
endif()
