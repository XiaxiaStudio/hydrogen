# Hydrogen benchmark results

Median wall-clock time in milliseconds over 3 fresh-process runs; outputs verified identical across languages. Speedup > 1 means Hydrogen is faster.

| benchmark | H (ms) | C++ (ms) | Go (ms) | Java (ms) | Python (ms) | Node.js (ms) |
|---|---:|---:|---:|---:|---:|---:|
| fib | 29.57 | 29.60 | 56.63 | 88.51 | 2098.44 | 208.83 |
| loop_sum | 0.92 | 0.97 | 35.80 | 71.16 | 7759.51 | 465.35 |
| sieve | 52.26 | 68.31 | 159.73 | 211.03 | 222.73 | 206.82 |
| sort | 189.76 | 182.96 | 246.83 | 339.64 | 3001.64 | 2579.66 |

## Speedups (H is faster when > 1)

| benchmark | H / C++ | H / Go | H / Java | H / Python | H / Node.js |
|---|---:|---:|---:|---:|---:|
| fib | 1.00x | 1.91x | 2.99x | 70.96x | 7.06x |
| loop_sum | 1.05x | 38.85x | 77.22x | 8420.92x | 505.02x |
| sieve | 1.31x | 3.06x | 4.04x | 4.26x | 3.96x |
| sort | 0.96x | 1.30x | 1.79x | 15.82x | 13.59x |

## Self-contained native backend

`--backend=native` emits AArch64 machine code, ELF headers, and its own syscall-only
runtime directly (no C/C++ compiler, assembler, linker, libc, or libm).

| benchmark | native (ms) | native / C++ | compile (ms) | ELF (KB) |
|---|---:|---:|---:|---:|
| fib | 159.78 | 5.40x | 2.9 | 68.1 |
| loop_sum | 135.85 | 140.57x | 2.8 | 68.1 |
| sieve | 422.12 | 6.18x | 2.9 | 68.3 |
| sort | 716.15 | 3.91x | 3.1 | 68.2 |

## Environment

- Hydrogen (H) 0.3.0
- g++ (Debian 14.2.0-19) 14.2.0
- Go go version go1.27.5 linux/arm64
- Java openjdk version "21.0.13.1" 2026-11-17 LTS
- Python 3.13.5
- Node.js v26.15.0
- Linux-6.18.65+rpt-rpi-2712-aarch64-with-glibc2.41

## H compile times (C++ backend, including the generated C++ compile)

| benchmark | compile ms |
|---|---:|
| fib | 2503.0 |
| loop_sum | 2472.2 |
| sieve | 2526.2 |
| sort | 2615.2 |

Notes:
- The C++ column is a hand-written C++ reference compiled with `-O3`; Hydrogen's default
  backend compiles to C++20 and therefore tracks the C++ reference closely.
- Go and Java were measured with the toolchains listed above (installed for this run).
  Short benchmarks include process/JVM startup; `loop_sum` in C++ benefits from loop
  closed-form optimization, while interpreted/JIT runtimes execute the real loop.
- The native backend is a self-contained AArch64 code generator covering the full core
  language plus JSON/IO/time/TCP; it has basic fast paths but no register allocation, SSA,
  inlining or loop optimizations, and is 3.9x-6.2x slower than `-O3` C++ (excluding
  `loop_sum`, where C++ folds the loop to a closed form).
