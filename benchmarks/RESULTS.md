# Hydrogen benchmark results

Median wall-clock time in milliseconds over 3 fresh-process runs; outputs verified identical across languages. Speedup > 1 means Hydrogen is faster.

| benchmark | H (ms) | C++ (ms) | Go (ms) | Java (ms) | Python (ms) | Node.js (ms) |
|---|---:|---:|---:|---:|---:|---:|
| fib | 29.67 | 29.85 | 56.60 | 81.20 | 2100.32 | 210.63 |
| loop_sum | 0.89 | 1.01 | 35.77 | 71.45 | 7774.89 | 464.29 |
| sieve | 52.02 | 68.62 | 159.64 | 218.13 | 222.77 | 207.04 |
| sort | 189.45 | 182.97 | 246.80 | 345.12 | 2978.76 | 2575.17 |

## Speedups (H is faster when > 1)

| benchmark | H / C++ | H / Go | H / Java | H / Python | H / Node.js |
|---|---:|---:|---:|---:|---:|
| fib | 1.01x | 1.91x | 2.74x | 70.79x | 7.10x |
| loop_sum | 1.14x | 40.27x | 80.43x | 8751.92x | 522.63x |
| sieve | 1.32x | 3.07x | 4.19x | 4.28x | 3.98x |
| sort | 0.97x | 1.30x | 1.82x | 15.72x | 13.59x |

## Self-contained native backend

`--backend=native` emits AArch64 machine code, ELF headers, and its own syscall-only
runtime directly (no C/C++ compiler, assembler, linker, libc, or libm).

| benchmark | native (ms) | native / C++ | compile (ms) | ELF (KB) |
|---|---:|---:|---:|---:|
| fib | 90.73 | 3.04x | 3.1 | 68.7 |
| loop_sum | 41.90 | 41.35x | 3.0 | 68.7 |
| sieve | 387.75 | 5.65x | 3.0 | 68.9 |
| sort | 613.58 | 3.35x | 3.2 | 68.7 |

## Environment

- Hydrogen (H) 0.4.0
- g++ (Debian 14.2.0-19) 14.2.0
- Go go version go1.27.5 linux/arm64
- Java openjdk version "21.0.13.1" 2026-11-17 LTS
- Python 3.13.5
- Node.js v26.15.0
- Linux-6.18.65+rpt-rpi-2712-aarch64-with-glibc2.41

## H compile times (C++ backend, including the generated C++ compile)

| benchmark | compile ms |
|---|---:|
| fib | 2574.5 |
| loop_sum | 2469.0 |
| sieve | 2552.6 |
| sort | 2603.1 |

Notes:
- The C++ column is a hand-written C++ reference compiled with `-O3`; Hydrogen's default
  backend compiles to C++20 and therefore tracks the C++ reference closely.
- Go and Java were measured with the toolchains listed above (installed for this run).
  Short benchmarks include process/JVM startup; `loop_sum` in C++ benefits from loop
  closed-form optimization, while interpreted/JIT runtimes execute the real loop.
- The native backend is a self-contained AArch64 code generator covering the full core
  language plus threads/FFI/JSON/IO/time/TCP; 0.4.0 adds scalar-local register promotion
  (X19-X28), integer fast paths/branch fusion/call fast paths and an Int-sort fast path.
  It still lacks Array<Bool> bit-packing, SSA/inlining/loop optimizations and deeper
  runtime tuning, and is 3.0x-5.7x slower than `-O3` C++ on fib/sieve/sort (excluding
  `loop_sum`, where C++ folds the loop to a closed form; the real-loop variant is ~29 ms
  C++ vs ~42 ms native).
