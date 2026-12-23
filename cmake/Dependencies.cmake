include(FetchContent)

# --- GoogleTest (only when tests are on) --------------------------
if(BPTREE_BUILD_TESTS)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK   OFF CACHE BOOL "" FORCE)   # we only need gtest

    FetchContent_Declare(googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.tar.gz
            URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
            SYSTEM)
    FetchContent_MakeAvailable(googletest)
endif()

# --- Google Benchmark (only when benchmarks are on) ---------------
if(BPTREE_BUILD_BENCH)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(benchmark
            URL https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz
            URL_HASH SHA256=acc5c7c0fbed855c4aaa2d7c3c36fb82b0c15c28f4e151e3f679c2fc0aa404af
            SYSTEM)
    FetchContent_MakeAvailable(benchmark)
endif()
