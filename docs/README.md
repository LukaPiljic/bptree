# Documentation

Start with the design overview, then read the pages in order. Each one explains the idea, shows it
on a real tree, and names the code that implements it.

| Page | What it covers |
|---|---|
| [Design overview](design.md) | goals, the one interface everything hangs on, the public API, what is planned |
| [1. Pages and node layout](01-pages-and-nodes.md) | page ids, the page header, leaf and inner layouts, capacity, object lifetime |
| [2. Splits and merges](02-splits-and-merges.md) | lookup, insert, copy-up and move-up, erase, borrow and merge, the free list, two merge policies |
| [3. Iterators and range scans](03-iterators.md) | what an iterator pins, `range`, `scan`, invalidation rules, fill factor |
| [4. The visualizer](04-visualizer.md) | the real tree in the browser: how it works, how to build it, how to publish it |

## Reference

| Where | What |
|---|---|
| [Decision records](adr/README.md) | why the big choices were made, and what was rejected |
| [Benchmarks](../bench/README.md) | results against `std::map`, the machine, how to reproduce them |
| [Tests](../tests/README.md) | the test layers and how to run long ones |
| [Tools](../tools/README.md) | the REPL, Graphviz output, the merge-policy experiment |
| [Measured data](data/README.md) | the CSV files behind the experiments, with the commands that made them |
| [Pictures](img/README.md) | the command behind every picture |
