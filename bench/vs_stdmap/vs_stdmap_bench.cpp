//
// Created by luka-piljic on 17/12/2026.
//

// The tree against std::map<uint64_t, uint64_t>, 10^4 to 10^7 keys. Every workload is one
// template in bench/common/workloads.hpp, instantiated for both contestants, so both sides
// run literally the same code: the same key sequence, the same probe order, the same seed.
// The tree also gets scan(callback), which std::map has no counterpart for.
//
// Memory: std::map counts its node bytes with an allocator, the tree reports every page it
// holds (stats().bytes_used); both appear as the bytes_per_key counter of the lookup runs.
//
// 10^7 entries take about 0.64 GB of real memory in std::map (a 48-byte node plus malloc's
// overhead) and about 0.47 GB in the tree (glibc spends 8 KiB on each page-aligned 4 KiB page).
// The runs are sequential, so about 1 GB of RAM is enough.
//
//   ./build/bench/bench/vs_stdmap/bptree_vs_stdmap_bench --benchmark_out=results.json
//       --benchmark_out_format=json --benchmark_repetitions=10
//       --benchmark_enable_random_interleaving=true                    (one command)

#include <benchmark/benchmark.h>

#include <cstdint>

#include "common/workloads.hpp"

namespace {

using bench::MapContestant;
using bench::TreeContestant;

void sizes(benchmark::Benchmark* b) {
    for (const std::int64_t n : {10'000, 100'000, 1'000'000, 10'000'000}) {
        b->Arg(n);
    }
}

void scan_sizes(benchmark::Benchmark* b) {
    for (const std::int64_t n : {10'000, 100'000, 1'000'000, 10'000'000}) {
        for (const std::int64_t length : {100, 10'000}) {
            if (length < n) {
                b->Args({n, length});
            }
        }
    }
}

// The build-whole-tree benchmarks take seconds at 10^7: milliseconds as the unit.
BENCHMARK(bench::BM_InsertRandom<TreeContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_InsertRandom<MapContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_InsertSequential<TreeContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_InsertSequential<MapContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_LookupHit<TreeContestant>)->Apply(sizes);
BENCHMARK(bench::BM_LookupHit<MapContestant>)->Apply(sizes);
BENCHMARK(bench::BM_LookupMiss<TreeContestant>)->Apply(sizes);
BENCHMARK(bench::BM_LookupMiss<MapContestant>)->Apply(sizes);
BENCHMARK(bench::BM_ScanIterator<TreeContestant>)->Apply(scan_sizes);
BENCHMARK(bench::BM_ScanIterator<MapContestant>)->Apply(scan_sizes);
BENCHMARK(bench::BM_ScanCallback<TreeContestant>)->Apply(scan_sizes);
BENCHMARK(bench::BM_Erase<TreeContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_Erase<MapContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);

}  // namespace
