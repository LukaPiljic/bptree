add_executable(bptree_property_tests
        differential_test.cpp)

target_include_directories(bptree_property_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(bptree_property_tests PRIVATE
        bptree::btree
        bptree_warnings
        GTest::gtest_main)

# `ctest -L property` runs only these.
gtest_discover_tests(bptree_property_tests PROPERTIES LABELS property)