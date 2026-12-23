//
// Created by luka-piljic on 17/12/2026.
//

// Micro benchmarks of the tree alone: insert, lookup, scan and erase at 10^4 to 10^6 keys.
// They answer "how fast is each operation" and "is the batch scan faster than the iterator",
// before any comparison (that is vs_stdmap/). The workload bodies live in
// bench/common/workloads.hpp, shared with vs_stdmap.
//
// Warm cache, in memory: one level of the tree costs a fix (a vector index and a pin count),
// not a disk read. Numbers from a disk-backed store would not be comparable.
//
//   ./build/bench/bench/micro/bptree_micro_bench --benchmark_filter=Scan
//       --benchmark_repetitions=10 --benchmark_report_aggregates_only=true   (one command)

#include <benchmark/benchmark.h>

#include <cstdint>

#include "common/workloads.hpp"

namespace {

using bench::TreeContestant;

void sizes(benchmark::Benchmark* b) {
    for (const std::int64_t n : {10'000, 100'000, 1'000'000}) {
        b->Arg(n);
    }
}

// (N, scan length): 100 keys at every size, 10,000 keys where the tree holds more.
void scan_sizes(benchmark::Benchmark* b) {
    for (const std::int64_t n : {10'000, 100'000, 1'000'000}) {
        for (const std::int64_t length : {100, 10'000}) {
            if (length < n) {
                b->Args({n, length});
            }
        }
    }
}

BENCHMARK(bench::BM_InsertRandom<TreeContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_InsertSequential<TreeContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);
BENCHMARK(bench::BM_LookupHit<TreeContestant>)->Apply(sizes);
BENCHMARK(bench::BM_LookupMiss<TreeContestant>)->Apply(sizes);
BENCHMARK(bench::BM_ScanIterator<TreeContestant>)->Apply(scan_sizes);
BENCHMARK(bench::BM_ScanCallback<TreeContestant>)->Apply(scan_sizes);
BENCHMARK(bench::BM_ScanReverse<TreeContestant>)->Apply(scan_sizes);
BENCHMARK(bench::BM_Erase<TreeContestant>)->Apply(sizes)->Unit(benchmark::kMillisecond);

}  // namespace
