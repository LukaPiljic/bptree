# Benchmarks

Benchmarks never run in CI. They run locally, and every committed result names its machine and
its conditions.

| Folder | What it measures |
|---|---|
| [`micro/`](micro) | the tree alone: search inside one node, insert, lookup (hit and miss), scans (iterator, `scan(callback)`, reverse) and erase, 10^4 to 10^6 keys |
| [`vs_stdmap/`](vs_stdmap) | the same workloads on the tree and on `std::map<uint64_t, uint64_t>`, 10^4 to 10^7 keys, time and bytes per key |
| [`fill_factor/`](fill_factor) | leaf fill by insert order and split policy, counted, not timed ([data](../docs/data/README.md#fill-factorcsv)) |
| [`common/`](common) | the workloads, each written once as a template, so both contestants run the same keys, probes and seed |
| [`plots/`](plots) | `plot.py`: Google Benchmark JSON to one CSV and the plots in [docs/img/bench](../docs/img/bench) |
| [`results/`](results) | the measured data behind every number below |

## Results: 2026-12-23, Intel Core Ultra 7 255H

Files: [`results/2026-12-23-core-ultra-7-255h-vs-stdmap.json`](results/2026-12-23-core-ultra-7-255h-vs-stdmap.json)
(everything with both contestants), [`...-micro.json`](results/2026-12-23-core-ultra-7-255h-micro.json)
(the tree's scans, the source of the reverse-scan numbers), and the summary
[`...-core-ultra-7-255h.csv`](results/2026-12-23-core-ultra-7-255h.csv) (median, min, max, stddev
per benchmark, plus bytes per key). Plots: [docs/img/bench](../docs/img/bench).

| | |
|---|---|
| CPU | Intel Core Ultra 7 255H, 16 cores (6 P-cores up to 5.1 GHz, 8 E, 2 LP-E), L2 3 MiB and L3 24 MiB as Google Benchmark reports them |
| Memory | 30 GB |
| OS, compiler | Ubuntu 24.04, Linux 7.0, GCC 13.3, `-O3 -DNDEBUG` (the `bench` preset), Google Benchmark 1.10.0 |
| Code | the benchmark sources in this repo, unchanged since the run |
| Keys, values | `uint64_t` / `uint64_t`; the tree on 4 KiB pages (254 entries per leaf), in memory, merge `Eager`, split `Half` |
| Pinning | `taskset -c 2`: one P-core, so the scheduler can't move the run onto an E-core |
| Repetitions | 10 per benchmark, `--benchmark_enable_random_interleaving`, the plots show the median with min to max as error bars |

**What was not controlled**, so read small differences as noise:

- **CPU governor `powersave`**, not `performance` (setting it needs root, which this machine's
  run did not have). Turbo was on. The random interleaving spreads frequency drift over all
  benchmarks instead of letting it hit one of them, but single repetitions still vary; the
  error bars show how much (the ascending-insert runs at 10^5 and 10^6 have one slow repetition
  each, for example).
- A **desktop session**: an editor, a browser and background services were running, not an
  idle machine. CPU use, the benchmark's own core included, was logged every ten seconds: 9% on
  average, above 15% in 7 of 213 samples.
- **Warm caches and in-memory pages.** One level of the tree costs a `fix` (an index and a
  counter), not a disk read. Numbers from a disk-backed store would measure something else.
- **`std::map` bytes per key count only the node allocations** (48 bytes: three pointers, a
  colour, the pair), not the malloc header. The tree's count is every page it holds, meta and
  inner pages included. Both are the memory the container asked for, not what the process
  really uses: resident memory with glibc is about 64 bytes per key for the map and 47 for the
  tree, because each page is allocated separately at a 4 KiB alignment and malloc spends 8 KiB
  on it. A buffer pool that allocates its frames as one block would not have that waste.
- **`std::map` was filled in random order**, so its nodes are scattered over the heap and a scan
  is a cache miss per step once the map outgrows the caches. A map filled in key order would
  scan much faster. The tree does not care about insert order for scans, because entries are
  contiguous in a leaf. Both contestants get the same insert order, the same keys and the same
  probes.

### Summary (median ns per operation; for scans, ns per key)

| Workload | 10^4 tree / map | 10^5 tree / map | 10^6 tree / map | 10^7 tree / map |
|---|---|---|---|---|
| insert, random order | 88 / 66 | 115 / 109 | 174 / 366 | 399 / 877 |
| insert, ascending | 25 / 34 | 33 / 44 | 38 / 92 | 44 / 136 |
| lookup, hit | 70 / 65 | 96 / 127 | 166 / 565 | 307 / 1,196 |
| lookup, miss | 70 / 64 | 97 / 125 | 159 / 600 | 287 / 1,198 |
| erase, random order | 97 / 92 | 122 / 149 | 189 / 469 | 438 / 1,081 |
| scan of 100, per key | 1.18 / 7.33 | 1.50 / 15.9 | 2.82 / 100 | 6.02 / 149 |
| scan of 10,000, per key | – | 0.39 / 14.6 | 0.91 / 103 | 2.11 / 138 |
| requested bytes per key | 26.2 / 48 | 21.6 / 48 | 23.5 / 48 | 23.6 / 48 |

| Random inserts | Ascending inserts |
|---|---|
| ![Random inserts](../docs/img/bench/insert-random.png) | ![Ascending inserts](../docs/img/bench/insert-sequential.png) |
| **Lookup, key present** | **Lookup, key absent** |
| ![Lookup, key present](../docs/img/bench/lookup-hit.png) | ![Lookup, key absent](../docs/img/bench/lookup-miss.png) |
| **Erase** | **Bytes per key** |
| ![Erase](../docs/img/bench/erase.png) | ![Bytes per key](../docs/img/bench/bytes-per-key.png) |
| **Scan of 100 keys** | **Scan of 10,000 keys** |
| ![Scan of 100 keys](../docs/img/bench/scan-100.png) | ![Scan of 10,000 keys](../docs/img/bench/scan-10000.png) |

What it says:

- **Small trees: `std::map` is ahead at 10^4 keys**, clearly for random inserts (66 against 88 ns)
  and slightly for lookups and erases. Everything fits in L2, and the map's pointer chase is
  cheap. The tree's binary search over a 4 KiB page plus the `fix` / `unfix` per level costs a
  few ns more. At 10^5 random inserts are close, and the tree is already ahead for lookups and
  erases.
- **Large trees: the tree wins.** At 10^6 and 10^7 keys random inserts are 2.1 to 2.2× faster,
  lookups 3.4 to 4.2× and erases about 2.5×. Once the data is bigger than the caches, every node
  visited is likely a cache miss: a lookup in a 10^7-entry red-black tree visits about 23 nodes
  on average, the tree 4 pages (its height at 10^7 keys; 3 at 10^6).
- **Scans: 6 to 114× faster than `std::map`**, for the contiguity reason above. The low end is
  100 keys from a container that fits in the caches, the high end 10,000 keys from 10^6.
  `scan(callback)` is about another 2× for long scans and makes no difference for short ones
  (table in [docs/03-iterators.md](../docs/03-iterators.md#the-batch-interface-scanlo-hi-callback)).
- **Half the requested bytes, about three quarters of the real memory.** About 23 bytes per key
  for 16 bytes of payload (69% leaf fill after random inserts) against 48 bytes per map node; in
  resident memory 47 against 64 (see above).

### What the workloads avoid

Four details that would skew the comparison, and did in an earlier version of this benchmark:

- **Destruction is not timed.** Freeing one node per key would add up to about 100 ns per insert
  to `std::map` and almost nothing to the tree.
- **Scans start at 2^18 different keys**, not at a few that stay cached. With 1,024 starts, a scan
  of 100 keys from a 10^7-key tree looked about twice as fast as it is.
- **Lookups and erases have their own random order.** In insert order, `std::map` would walk
  nodes that lie next to each other on the heap.
- **Every "clustered" key of the fill-factor experiment belongs to a run**, with no ascending
  filler.

## How to reproduce

```sh
cmake --preset bench && cmake --build --preset bench

# vs std::map (about 35 minutes at 10 repetitions, 1 GB of RAM at 10^7)
taskset -c 2 ./build/bench/bench/vs_stdmap/bptree_vs_stdmap_bench \
    --benchmark_repetitions=10 --benchmark_enable_random_interleaving=true \
    --benchmark_out=bench/results/<date>-<machine>-vs-stdmap.json --benchmark_out_format=json

# the tree's scans, reverse included (about 2 minutes)
taskset -c 2 ./build/bench/bench/micro/bptree_micro_bench --benchmark_filter='TreeContestant>/.*/' \
    --benchmark_repetitions=10 --benchmark_enable_random_interleaving=true \
    --benchmark_out=bench/results/<date>-<machine>-micro.json --benchmark_out_format=json

# Google Benchmark writes the host name into the JSON; drop it before committing
sed -i 's/"host_name": "[^"]*"/"host_name": "redacted"/' bench/results/<date>-<machine>-*.json

# CSV and plots (Python 3 with matplotlib: pip install -r bench/plots/requirements.txt)
python3 bench/plots/plot.py bench/results/<date>-<machine>-vs-stdmap.json \
    bench/results/<date>-<machine>-micro.json \
    --csv bench/results/<date>-<machine>.csv --out docs/img/bench
```

Pick a P-core for `taskset` (`cat /sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_max_freq`: the
highest number) and, if you have root, set the governor first:
`sudo cpupower frequency-set -g performance`. Files in `bench/results/` are tracked, so write
throwaway runs somewhere else, such as `build/`.
