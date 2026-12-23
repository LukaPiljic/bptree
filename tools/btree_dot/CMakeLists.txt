add_executable(btree_dot main.cpp)
target_link_libraries(btree_dot PRIVATE bptree::btree bptree_warnings)

# Keep BPTREE_ASSERT (and with it validate()) alive in Release builds too, as tools/viz does:
# assert.hpp switches on NDEBUG, and a tool that prints "ok" after a validate() that checked
# nothing is worse than one that stops on a broken tree.
target_compile_options(btree_dot PRIVATE -UNDEBUG)

# Arguments at the edges: an erase range at the largest key must end (it used to wrap around
# and grow without bound), and a key count above the cap is refused with the usage message.
if(BPTREE_BUILD_TESTS)
    add_test(NAME btree_dot_erase_at_max_key
            COMMAND btree_dot 3 asc 128 erase=18446744073709551610-18446744073709551615)
    add_test(NAME btree_dot_refuses_huge_count COMMAND btree_dot 99999999999999 asc 128)
    set_tests_properties(btree_dot_erase_at_max_key btree_dot_refuses_huge_count
            PROPERTIES TIMEOUT 20)
    set_tests_properties(btree_dot_refuses_huge_count PROPERTIES WILL_FAIL TRUE)
endif()
