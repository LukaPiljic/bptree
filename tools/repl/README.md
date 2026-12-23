# The REPL

A tiny shell over one tree (8-byte keys and values, 256-byte pages), for live demos and for poking
at edge cases by hand. One command per line on stdin, so a demo is a script.

- Commands: `insert k v`, `get k`, `del k`, `scan lo hi`, `dump` (→ btree_dot), `stats`, `validate`
- Demo helpers: `fill n asc|desc|rand`, `rscan lo hi`, `reset [half|append] [eager|lazy]`, `help`, `quit`
- Smoke test: `ctest -R repl_smoke` pipes [smoke.txt](smoke.txt) in and checks the output

```sh
cmake --workflow --preset debug
./build/debug/tools/repl/bptree_repl          # interactive, `help` lists the commands

# The fill-factor result in four lines: ascending keys leave leaves about half full (57% on
# these 256-byte pages), unless the rightmost leaf splits unevenly.
printf 'fill 1000 asc\nstats\nreset append\nfill 1000 asc\nstats\n' | ./build/debug/tools/repl/bptree_repl

# A picture of a small tree
printf 'fill 40 rand\ndump tree.dot\n' | ./build/debug/tools/repl/bptree_repl && dot -Tsvg tree.dot -o tree.svg
```

Typos and bad numbers print `error: ...` and the shell goes on; a broken invariant (`validate`)
aborts, as everywhere else in the repo. Debug builds also check after every command that no page
is left pinned.
