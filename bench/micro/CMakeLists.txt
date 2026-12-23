add_executable(bptree_micro_bench
        search_bench.cpp
        tree_bench.cpp)
# bench/ itself, so benchmarks include the shared workloads as "common/workloads.hpp".
target_include_directories(bptree_micro_bench PRIVATE ${PROJECT_SOURCE_DIR}/bench)
target_link_libraries(bptree_micro_bench PRIVATE
        bptree::btree
        bptree_warnings
        benchmark::benchmark_main)
