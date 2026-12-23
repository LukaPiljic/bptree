add_executable(merge_policy_experiment main.cpp)
target_link_libraries(merge_policy_experiment PRIVATE bptree::btree bptree_warnings)
# The census helper lives with the tests (tests/support/page_census.hpp): the tests check it
# after every drain, this tool prints it.
target_include_directories(merge_policy_experiment PRIVATE ${PROJECT_SOURCE_DIR}/tests)
