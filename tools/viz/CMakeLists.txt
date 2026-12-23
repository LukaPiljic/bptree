# The WebAssembly visualizer: viz::Session compiled with Emscripten and bound with embind.
# Configure with the wasm preset (cmake --workflow --preset wasm), after
#   source ~/emsdk/emsdk_env.sh
# The headers in this directory (snapshot, json_writer, session) are plain C++ and are tested
# natively by tests/unit/viz_*_test.cpp; only bindings.cpp needs Emscripten.

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "BPTREE_BUILD_VIZ needs the Emscripten toolchain: use the wasm preset")
endif()

option(BPTREE_VIZ_SINGLE_FILE "Inline the .wasm into the .mjs (for hosts without CI)" OFF)

add_executable(bptree_viz bindings.cpp)
set_target_properties(bptree_viz PROPERTIES SUFFIX ".mjs")
target_include_directories(bptree_viz PRIVATE ${PROJECT_SOURCE_DIR}/tools)
target_link_libraries(bptree_viz PRIVATE bptree::btree bptree_warnings)

# Keep BPTREE_ASSERT (and with it validate()) alive in this Release build: assert.hpp switches
# on NDEBUG, which CMAKE_BUILD_TYPE=Release defines. A visualizer that silently draws a broken
# tree is worse than one that stops; in wasm an assertion aborts the module, and the page
# reports it and replays (web/src/lib/controller.ts).
target_compile_options(bptree_viz PRIVATE -UNDEBUG)

target_link_options(bptree_viz PRIVATE
        -lembind
        -sMODULARIZE=1
        -sEXPORT_ES6=1
        -sEXPORT_NAME=createBptreeViz
        -sENVIRONMENT=web,node
        -sALLOW_MEMORY_GROWTH=1)
if(BPTREE_VIZ_SINGLE_FILE)
    target_link_options(bptree_viz PRIVATE -sSINGLE_FILE=1)
endif()

# The page loads the module from web/wasm/ (ignored by git).
set(BPTREE_VIZ_WEB_DIR ${PROJECT_SOURCE_DIR}/web/wasm)
set(BPTREE_VIZ_COPY_WASM)
if(NOT BPTREE_VIZ_SINGLE_FILE)
    set(BPTREE_VIZ_COPY_WASM COMMAND ${CMAKE_COMMAND} -E copy
            $<TARGET_FILE_DIR:bptree_viz>/bptree_viz.wasm ${BPTREE_VIZ_WEB_DIR}/)
endif()
add_custom_command(TARGET bptree_viz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${BPTREE_VIZ_WEB_DIR}
        COMMAND ${CMAKE_COMMAND} -E rm -f ${BPTREE_VIZ_WEB_DIR}/bptree_viz.wasm
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:bptree_viz> ${BPTREE_VIZ_WEB_DIR}/
        ${BPTREE_VIZ_COPY_WASM}
        VERBATIM)

# Node tests, run by ctest in the wasm preset.
find_program(NODE_EXECUTABLE node REQUIRED)
add_test(NAME viz_smoke
        COMMAND ${NODE_EXECUTABLE} ${PROJECT_SOURCE_DIR}/web/test/smoke.mjs
                $<TARGET_FILE:bptree_viz>)
# The pure JavaScript modules of the page (player, URL state, input parsing): node:test.
file(GLOB BPTREE_WEB_UNIT_TESTS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/web/test/*.test.mjs)
add_test(NAME web_unit COMMAND ${NODE_EXECUTABLE} --test ${BPTREE_WEB_UNIT_TESTS})
