# docs/data

Measured data behind the docs pages, committed with the exact command that made it, so every
number in the docs can be reproduced.

## `merge-policy-space.csv`

What `MergePolicy::Eager` and `MergePolicy::OnlyWhenEmpty` do to space under delete-heavy
workloads. Used in the experiment table of
[02-splits-and-merges.md](../02-splits-and-merges.md#the-experiment).

```sh
cmake --workflow --preset release
./build/release/tools/merge_policy_experiment/merge_policy_experiment > docs/data/merge-policy-space.csv
```

Defaults: 1,000,000 keys, seed 42 (`merge_policy_experiment [keys] [seed]`). It takes about 5 s in
release. It counts pages, not time, so the file comes out the same, byte for byte, on every
machine with the same standard library (libstdc++ here: `std::ranges::shuffle` picks the keys,
and its output is not fixed across standard libraries).

For each policy and workload, a fresh tree on 4 KiB pages with 8-byte keys and values:
`load` inserts the keys, the workload phase runs (`random-erase`: erase a random 90%;
`range-erase`: erase the smallest 90%; `steady`: as many ops as keys, 50% insert of a new key and
50% erase of a present one), and `refill` inserts new random keys until the tree holds the
original number again. One line after each phase.

| Column | Meaning |
|---|---|
| `policy` | `eager` or `only-when-empty` |
| `workload` | `random-erase`, `range-erase` or `steady` |
| `phase` | `load`, the workload's name, or `refill` |
| `keys` | keys in the tree |
| `height` | tree height (1 = the root is a leaf) |
| `tree_pages` | pages reachable from the root, leaves included |
| `leaves` | leaf pages |
| `free_pages` | pages on the tree's free list |
| `store_pages` | pages the store has handed out: meta + `tree_pages` + `free_pages` |
| `avg_leaf_fill` | keys / (leaves × 254), from 0 to 1 |
| `leaves_per_10k_scan` | leaves a scan of 10,000 consecutive keys from the median key touches |

## `fill-factor.csv`

How full the leaves are after inserting N keys in four orders, under both leaf split policies
(`SplitPolicy::Half`, the textbook 50/50 split, and `SplitPolicy::RightmostAppend`, which keeps
90% in the left leaf when a key is appended to the rightmost leaf). Used in the fill-factor
section of [03-iterators.md](../03-iterators.md#fill-factor-and-the-uneven-rightmost-split).

```sh
cmake --preset bench && cmake --build --preset bench
./build/bench/bench/fill_factor/fill_factor_experiment > docs/data/fill-factor.csv
```

A fresh tree per line, 4 KiB pages, 8-byte keys and values (254 per leaf), merge policy
`Eager`, seed 12345. Nothing is timed, so the file is the same on every machine with libstdc++.
Every key of the `clustered` order belongs to a run: run lengths are drawn until they add up to N.
(An earlier version filled the second half of that order with ascending keys, which made the 90/10
split look useful for clustered inserts.)

| Column | Meaning |
|---|---|
| `order` | `ascending`, `descending`, `random` (a shuffle of 0..N-1), `clustered` (runs of 1 to 100 consecutive keys, runs in random order) |
| `n` | keys inserted |
| `split_policy` | `half` or `rightmost-append` |
| `height` | tree height (1 = the root is a leaf) |
| `leaves` | leaf pages |
| `avg_leaf_fill` | keys / (leaves × 254), from 0 to 1 |
| `bytes_per_key` | all pages of the tree (meta, inner, leaves) × 4096 / keys |
