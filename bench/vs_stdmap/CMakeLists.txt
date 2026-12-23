add_executable(bptree_vs_stdmap_bench vs_stdmap_bench.cpp)
target_include_directories(bptree_vs_stdmap_bench PRIVATE ${PROJECT_SOURCE_DIR}/bench)
target_link_libraries(bptree_vs_stdmap_bench PRIVATE
        bptree::btree
        bptree_warnings
        benchmark::benchmark_main)
