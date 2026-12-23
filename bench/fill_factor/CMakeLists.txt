# Not a benchmark: nothing is timed, it prints the shape of trees built in different orders.
add_executable(fill_factor_experiment main.cpp)
target_link_libraries(fill_factor_experiment PRIVATE bptree::btree bptree_warnings)
