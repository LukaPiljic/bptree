add_executable(bptree_repl main.cpp)
target_link_libraries(bptree_repl PRIVATE bptree::btree bptree_warnings)

# Keep BPTREE_ASSERT (and with it validate()) alive in Release builds too, as tools/viz does:
# assert.hpp switches on NDEBUG, and a tool that prints "ok" after a validate() that checked
# nothing is worse than one that stops on a broken tree.
target_compile_options(bptree_repl PRIVATE -UNDEBUG)

# Smoke test: a short script piped in, the output must contain the expected lines.
if(BPTREE_BUILD_TESTS)
    add_test(NAME repl_smoke
            COMMAND ${CMAKE_COMMAND} -DREPL=$<TARGET_FILE:bptree_repl>
                    -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/smoke.txt
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/smoke_test.cmake)
endif()
