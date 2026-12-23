#!/usr/bin/env python3
"""Benchmark JSON -> tidy CSV + the PNGs in the README.

Reads Google Benchmark JSON files (run with --benchmark_repetitions, so every benchmark has
one entry per repetition), writes one CSV row per (workload, contestant, N, statistic), and
one PNG per workload: N on a log axis, nanoseconds per operation (or per key for scans), one
line per contestant, the median as the point and the min..max of the repetitions as the
error bar. Also a bytes-per-key plot and the fill-factor chart from docs/data/fill-factor.csv.

    python3 bench/plots/plot.py bench/results/*.json \\
        --csv bench/results/summary.csv --out docs/img/bench

Google Benchmark's own CSV reporter is deprecated, so the CSV is written here.
"""

import argparse
import csv
import json
import re
import statistics
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

# One colour per contestant, fixed for every chart (the colour follows the entity, never its
# rank). Slots 1-4 of the reference categorical palette, validated together: they pass the
# colour-vision checks, and three sit below 3:1 contrast on white, so every line is also named
# at its end and has its own marker, and the CSV is the table view.
SERIES = {
    "tree": ("B+ tree", "#257de0", "o"),
    "map": ("std::map", "#f47230", "s"),
    "tree-scan": ("B+ tree scan(callback)", "#00b894", "D"),
    "tree-reverse": ("B+ tree reverse iterator", "#f2a600", "^"),
}
TEXT = "#191919"
TEXT_2 = "#666666"
GRID = "#e6e6e6"

NAME = re.compile(r"BM_(\w+)<(\w+)Contestant>/(\d+)(?:/(\d+))?")

WORKLOADS = {  # benchmark name -> (file name, title, y label)
    "InsertRandom": ("insert-random", "Insert, random order", "ns per insert"),
    "InsertSequential": ("insert-sequential", "Insert, ascending order", "ns per insert"),
    "LookupHit": ("lookup-hit", "Point lookup, key present", "ns per lookup"),
    "LookupMiss": ("lookup-miss", "Point lookup, key absent", "ns per lookup"),
    "Erase": ("erase", "Erase every key, random order", "ns per erase"),
}


def contestant_of(bench, who):
    if who == "Map":
        return "map"
    return {"ScanCallback": "tree-scan", "ScanReverse": "tree-reverse"}.get(bench, "tree")


def load(paths):
    """{(workload, contestant, n, length): {"ns": [...], "bytes": [...]}}, plus contexts.

    A (workload, contestant) pair found in more than one file is taken from the first file
    that has it, so every line of a plot comes from one run.
    """
    runs = defaultdict(lambda: {"ns": [], "bytes": []})
    seen_in = {}
    contexts = []
    for path in paths:
        data = json.loads(Path(path).read_text())
        contexts.append((path, data.get("context", {})))
        for b in data["benchmarks"]:
            if b.get("run_type") != "iteration":
                continue  # aggregates are recomputed here from the repetitions
            m = NAME.search(b["run_name"])
            if not m:
                continue  # e.g. the single-node search benchmarks
            bench, who, n, length = m.group(1), m.group(2), int(m.group(3)), m.group(4)
            workload = bench if not bench.startswith("Scan") else f"Scan{length}"
            contestant = contestant_of(bench, who)
            if seen_in.setdefault((workload, contestant), path) != path:
                continue
            key = (workload, contestant, n, int(length) if length else 0)
            runs[key]["ns"].append(1e9 / b["items_per_second"])
            if "bytes_per_key" in b:
                runs[key]["bytes"].append(b["bytes_per_key"])
    return runs, contexts


def write_csv(runs, path):
    with open(path, "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["workload", "contestant", "n", "scan_length", "statistic", "value", "unit"])
        for (workload, contestant, n, length), r in sorted(runs.items()):
            ns = r["ns"]
            rows = [
                ("median", statistics.median(ns)),
                ("min", min(ns)),
                ("max", max(ns)),
                ("stddev", statistics.stdev(ns) if len(ns) > 1 else 0.0),
                ("repetitions", len(ns)),
            ]
            for stat, value in rows:
                unit = "count" if stat == "repetitions" else "ns_per_op"
                w.writerow([workload, contestant, n, length, stat, f"{value:.4f}", unit])
            if r["bytes"]:
                w.writerow([workload, contestant, n, length, "bytes_per_key",
                            f"{statistics.median(r['bytes']):.4f}", "bytes"])


def style(ax, title, ylabel, xlabel="keys in the container (log scale)"):
    ax.set_title(title, color=TEXT, fontsize=12, loc="left", pad=10)
    ax.set_xlabel(xlabel, color=TEXT_2, fontsize=9)
    ax.set_ylabel(ylabel, color=TEXT_2, fontsize=9)
    ax.tick_params(colors=TEXT_2, labelsize=8, length=0)
    ax.grid(True, which="major", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)


def line_plot(series, title, ylabel, path, log_y=False, tree_label=None):
    """series: {contestant: [(n, median, lo, hi), ...]}. Every line is named at its end, so
    there is no legend."""
    fig, ax = plt.subplots(figsize=(6.4, 3.8), dpi=150)
    ends = []
    for contestant in SERIES:  # fixed order, fixed colours
        points = sorted(series.get(contestant, []))
        if not points:
            continue
        label, color, marker = SERIES[contestant]
        if contestant == "tree" and tree_label:
            label = tree_label
        xs = [p[0] for p in points]
        ys = [p[1] for p in points]
        err = [[p[1] - p[2] for p in points], [p[3] - p[1] for p in points]]
        ax.errorbar(xs, ys, yerr=err, color=color, marker=marker, markersize=5, linewidth=2,
                    capsize=3, elinewidth=1, label=label)
        ends.append((xs[-1], ys[-1], label))
    ax.set_xscale("log")
    if log_y:
        ax.set_yscale("log")
    else:
        ax.set_ylim(bottom=0)
    ax.margins(x=0.08)
    style(ax, title, ylabel)
    fig.tight_layout(rect=(0, 0, 0.76, 1))  # the right quarter holds the line names
    label_ends(ax, ends)
    fig.savefig(path, metadata={"Software": None})
    plt.close(fig)


def label_ends(ax, ends, gap_pt=10):
    """Names each line at its last point, nudging labels apart vertically so lines that end
    close together (or on top of each other) keep readable names."""
    to_pt = 72 / ax.figure.dpi
    placed = []  # (y in points, x, y, label), ascending y
    for x, y, label in ends:
        placed.append((ax.transData.transform((x, y))[1] * to_pt, x, y, label))
    placed.sort()
    shifted = []
    for y_pt, x, y, label in placed:
        if shifted and y_pt - shifted[-1][0] < gap_pt:
            y_pt = shifted[-1][0] + gap_pt
        shifted.append((y_pt, x, y, label))
    for (y_pt, x, y, label), (orig_pt, *_rest) in zip(shifted, placed):
        ax.annotate(label, (x, y), xytext=(6, y_pt - orig_pt), textcoords="offset points",
                    va="center", fontsize=8, color=TEXT)


def summarize(runs, workload, field="ns", length=None):
    series = defaultdict(list)
    for (w, contestant, n, l), r in runs.items():
        if w != workload or (length is not None and l != length) or not r[field]:
            continue
        values = r[field]
        series[contestant].append((n, statistics.median(values), min(values), max(values)))
    return series


def fill_factor_plot(csv_path, path):
    rows = list(csv.DictReader(open(csv_path)))
    rows = [r for r in rows if r["n"] == "1000000"]
    orders = ["ascending", "descending", "random", "clustered"]
    policies = [("half", "50/50 split", "#257de0"),
                ("rightmost-append", "90/10 split of the rightmost leaf", "#00b894")]
    fig, ax = plt.subplots(figsize=(6.4, 3.4), dpi=150)
    width = 0.38
    for i, (policy, label, color) in enumerate(policies):
        for j, order in enumerate(orders):
            fill = next(float(r["avg_leaf_fill"]) for r in rows
                        if r["order"] == order and r["split_policy"] == policy)
            x = j + (i - 0.5) * (width + 0.02)
            ax.bar(x, fill * 100, width, color=color, label=label if j == 0 else None)
            ax.annotate(f"{fill * 100:.0f}%", (x, fill * 100), xytext=(0, 3),
                        textcoords="offset points", ha="center", fontsize=8, color=TEXT)
    ax.set_xticks(range(len(orders)), orders)
    ax.set_ylim(0, 118)
    style(ax, "Average leaf fill after 10^6 inserts", "leaf fill (%)", xlabel="insert order")
    ax.grid(True, axis="y", color=GRID, linewidth=0.8)
    ax.grid(False, axis="x")
    ax.legend(frameon=False, fontsize=8, labelcolor=TEXT, loc="upper left", ncols=2)
    fig.tight_layout()
    fig.savefig(path, metadata={"Software": None})
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("json", nargs="+", help="Google Benchmark JSON files")
    parser.add_argument("--csv", required=True, help="tidy CSV to write")
    parser.add_argument("--out", required=True, help="directory for the PNGs")
    parser.add_argument("--fill-factor", default="docs/data/fill-factor.csv")
    args = parser.parse_args()

    runs, contexts = load(args.json)
    write_csv(runs, args.csv)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    for workload, (stem, title, ylabel) in WORKLOADS.items():
        line_plot(summarize(runs, workload), title, ylabel, out / f"{stem}.png")
    for length in (100, 10000):
        line_plot(summarize(runs, f"Scan{length}"), f"Range scan of {length:,} keys",
                  "ns per key scanned", out / f"scan-{length}.png", log_y=True,
                  tree_label="B+ tree iterator")
    line_plot(summarize(runs, "LookupHit", field="bytes"), "Memory per key",
              "requested bytes per key (all pages or nodes)", out / "bytes-per-key.png")
    fill_factor_plot(args.fill_factor, out / "fill-factor.png")

    for path, ctx in contexts:
        print(f"{path}: {ctx.get('date', '?')}, {ctx.get('num_cpus', '?')} CPUs at "
              f"{ctx.get('mhz_per_cpu', '?')} MHz, build {ctx.get('library_build_type', '?')}")
    print(f"wrote {args.csv} and {len(list(out.glob('*.png')))} PNGs in {out}")


if __name__ == "__main__":
    main()
