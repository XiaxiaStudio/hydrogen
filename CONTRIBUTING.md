# Contributing to Hydrogen

Hydrogen (H) is a statically typed, native-compiled programming language implemented in C++20 with **no third-party dependencies** and its own backends (no C compiler/assembler/linker at build time of H programs).

## Getting started

Requirements: Linux with `g++` (C++20, e.g. GCC 14), Python 3, GNU make. For x86-64 work on an ARM64 host: `qemu-x86_64-static` and an x86-64 toolchain/sysroot (see `docs/X64_BACKEND.md`, `docs/CROSS_PLATFORM.md`).

```sh
make -j4                 # build ./build/hydrogen
python3 tests/run_tests.py           # end-to-end suite (host-native: AArch64 or x86-64)
python3 tests/native_diff.py         # frozen golden audit
python3 tests/x64/run_x64_tests.py   # x86-64 suite (qemu on ARM64 hosts)
python3 tests/x64_corpus_audit.py    # cross-target corpus audit
python3 tests/games/run_game_tests.py
python3 tests/windows/run_windows_tests.py   # local Windows target structural tests
bash tests/run_sanitizers.sh         # ASan/UBSan suite (slow; --full gate)
python3 tests/release_check.py --full  # release gate
./build/hydrogen fmt --check --quiet # formatting
```

`tests/run_tests.py` is host-architecture-aware: on AArch64 Linux the default target is
aarch64-linux (AAPCS64 FFI runs; self-contained ELF `e_machine=183`), while on x86-64 Linux
the default target is x86_64-linux (the AAPCS64 FFI fixture must be rejected with H0802;
static ELF `e_machine=62`). Both hosts report 634 checks. `tests/x64/run_x64_tests.py` reports
307 checks on an AArch64 host with qemu and 305 on an x86-64 host, because the
`$HYDROGEN_QEMU` cross-run checks only apply when target != host. WSL1 is a syscall
translation layer, not a real Linux kernel, and can fail the three TCP fixtures; do not use
it to validate Linux socket semantics.

Read `docs/COMPILER.md` (architecture), `docs/SPEC.md` (language), `docs/X64_BACKEND.md`, `docs/WINDOWS_BACKEND.md`, `docs/CROSS_PLATFORM.md`, `docs/1.0_PLAN.md` (scope and L0/L1/L2 priorities), `docs/RELEASE_CHECKLIST.md`.

## Ground rules

- **No external build toolchain for generated programs**: Linux targets emit static ELF64 with raw syscall runtimes; `extern "C"` programs may emit dynamic ELF (FFI). Windows target emits PE32+ with explicit kernel32 imports. Do not introduce libc/libm/pthread dependencies into non-FFI runtimes.
- **Cross-platform parity**: keep `--target=aarch64-linux` (default) and `--target=x86_64-linux` outputs byte-identical for programs using only deterministic features; new language features should either work on all backends or give a clear `x64 backend: ...` / `... target yet` diagnostic.
- **Golden tests**: every new feature needs `tests/run/NAME.hydro` + `.out` (and `.exit`/`.err` when relevant) or `tests/compile_fail/NAME.hydro` + `.err`; deterministic output only (no timings/paths). Update `tests/native_diff_report.md` only through `python3 tests/native_diff.py --write-report` when counts legitimately change. x86-64 fixtures live under `tests/x64/` and are driven by `tests/x64/run_x64_tests.py`; keep them loopback-only and fast.
- **Formatting**: run `./build/hydrogen fmt` on new `.hydro` fixtures; `fmt --check` covers the whole tree.
- **Docs**: update `docs/SPEC.md` for language changes, `docs/X64_BACKEND.md` §-numbered sections for x64 additions, `README.md`/`docs/1.0_PLAN.md`/`docs/CHANGELOG.md` for user-visible features and test counts. Timeline notes for maintainers are written in Simplified Chinese.
- **Stability**: no crashes/hangs on malformed input; bounded diagnostics (`formatDiagnostic` truncation); recursion/instantiation limits must produce diagnostics, not stack overflow.
- **Security/AV**: do not disable antivirus or bypass security software; test Windows exes from a user-trusted directory (see `docs/WINDOWS_BACKEND.md`).
- **Windows host**: only connect when the maintainer has the Windows test host powered on; never store credentials/passwords in the repo.

## Submitting changes

1. Branch from `main`, keep changes scoped, build with `make -j4` (0 warnings under `-Wall -Wextra`).
2. Run the relevant local checks above; run `bash tests/run_sanitizers.sh` for runtime/codegen changes.
3. Commit with a descriptive message; do not push unless you are the maintainer/authorized. AI/agent-produced commits use the DeepSeek identity (`DeepSeek <370886271+deepseek-ai-bot@users.noreply.github.com>`, linked to GitHub `deepseek-ai-bot` with the DeepSeek avatar) — see `docs/CHANGELOG.md`.
4. For release milestones, follow `docs/RELEASE_CHECKLIST.md`.

## License

By contributing you agree that your contributions are licensed under the MIT License (see `LICENSE`).
