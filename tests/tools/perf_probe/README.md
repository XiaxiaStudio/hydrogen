# Native backend perf probe

Analysis-only tooling for `task-13` / `docs/PERF_PLAN.md`. Nothing here is part
of the compiler or the test gate; `probe.py` uses the existing
`build/hydrogen` and never runs `make`, so it is safe to run while other agents
are editing `src/`.

Everything it builds goes into `/tmp/hydrogen_perf_probe` (override with
`PERF_PROBE_DIR`). The repository is not modified.

## Usage

```bash
python3 tests/tools/perf_probe/probe.py            # all sections, 3 timed runs
python3 tests/tools/perf_probe/probe.py --section bench
python3 tests/tools/perf_probe/probe.py --section variants
python3 tests/tools/perf_probe/probe.py --section micro
python3 tests/tools/perf_probe/probe.py --runs 5
python3 tests/tools/perf_probe/probe.py --no-build  # reuse scratch binaries
```

`probe.py` compiles `icount.c` with `gcc`, builds each `.hydro` with
`build/hydrogen build <file> --backend=native --release`, and each `.cpp` with
the same flags as `benchmarks/run_bench.py`
(`g++ -O3 -DNDEBUG -std=gnu++20 -fwrapv`). Each row prints median wall time
(ms), whole-process user instructions and CPU cycles (from `icount`), IPC, and
the program's output so results can be checked against the expected checksum.

`icount` needs `kernel.perf_event_paranoid <= 2` (user-space counting of one's
own child; no root, no `perf` tool):

```bash
gcc -O2 tests/tools/perf_probe/icount.c -o /tmp/icount
/tmp/icount /tmp/some_native_binary   # prints instr=... cycles=... on stderr
```

## What each file measures

### Benchmarks
The four `benchmarks/*.hydro` files against `benchmarks/*.cpp` (the C++ -O3
reference).

### Native phase variants (`variants/*.hydro`)
| file | isolates |
|---|---|
| `sort_gen.hydro` | LCG generation + `Array.push` (no sort/checksum) |
| `sort_nosort.hydro` | generation + `Array.sort()` (no checksum) |
| `sort_pushonly.hydro` | pure `push` loop (push call + buffer growth/realloc) |
| `sieve_fill.hydro` | `filled_array(true, n+1)` + two stores (no marking/count) |
| `sieve_nocount.hydro` | fill + marking loops (no final count loop) |
| `loop_sum_real.hydro` | `while i <= n { s += i; i += 1 }` with `n` from argv (`args()`), so future constant propagation/closed-form passes cannot fold it; default `n=50000000` |

Differences between these rows give the phase breakdown used in
`docs/PERF_PLAN.md` (e.g. `sort` runtime = `sort_nosort - sort_gen`,
checksum = `sort - sort_nosort`, realloc cost ≈ `sort_pushonly - pure loop`).

### C++ reference variants (`variants/*.cpp`)
| file | isolates |
|---|---|
| `sort_phases.cpp` | argv `0` gen, `1` +`std::sort`, `2` + checksum |
| `sieve_layout.cpp` | argv `0` `vector<uint8_t>`, `1` `vector<int64_t>`, `2` `vector<bool>` (the official reference uses `vector<bool>`) |
| `loop_sum_real.cpp` | C++ real loop with `volatile n` (defeats g++ final-value replacement) |
| `sort_counts.cpp` | counts heapsort sift steps / comparisons / swaps for the exact `emitArrSort` algorithm on the sort input; the basis for the 10-instruction-per-comparator model |

### Runtime microbenchmarks (`micro/*.hydro`)
| file | work |
|---|---|
| `map_micro.hydro` | 4000 `Map<Int,Int>` inserts + 4000 lookups (linear scan + `blr` eq callback) |
| `clone_micro.hydro` | 200 value-semantics copies of a 100k `Array<Int>` (20M elements) |
| `alloc_micro.hydro` | 300k `var a: Array<Int> = [i]` allocations |
| `format_micro.hydro` | 200k `format("{}", i)` calls |
| `concat_micro.hydro` | 5000 growing `s = s + "x"` concatenations |

## Caveats

- Wall times are noisy on a shared machine (other agents/CPU frequency); the
  same binary can be 2–3x slower in wall time while instruction counts stay
  identical. Use instruction/cycle counts for attribution and re-time in a
  quiet environment for the final numbers.
- `icount` counts the whole process. C++ references include libc/stdio startup
  (~1M instructions); H native startup is ~1–2K. For `loop_sum` folded to O(1)
  startup dominates both sides.
- The instruction-count baselines in `docs/PERF_PLAN.md` were captured from the
  06:31 build of `build/hydrogen`; rebuilding with in-progress changes (e.g.
  register promotion, branch fast paths) will change them.
