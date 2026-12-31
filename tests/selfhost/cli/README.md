# CLI differential fixtures (H compiler)

The CLI scenarios live as embedded fixtures in `tests/selfhost/run_cli_checks.py` so
each case is generated in a fresh temporary directory on both sides and compared
byte-for-byte. No extra standalone fixture files are required.

Task-91 added `explain_full`, `doc_impl`, `tour_basic`, `test_mode_args`,
`project_path_dependency`. Task-92 added:

- `fmt_full` (full token/parser/comment/blank-line formatting of `tests/fmt/messy.input.txt`,
  `--check`, idempotency, `--quiet`, snapshot)
- `test_imported_blocks` (test blocks collected through imports, `test` and `run --test-mode`)
- `project_explicit_dependency` (explicit-file project mode: path dependency + lock,
  `[ffi] includes` gating for extern declarations, check/run/build, version mismatch)

Run with:

```sh
python3 tests/selfhost/run_cli_checks.py \
  --reference /tmp/hbuild1420rel/hydrogen \
  --candidate /tmp/hc92_fix2
```

Current result: **37 passed, 5 failed, 42 total**. Remaining scenarios are task-89
(`mcp_session`, `mcp_tools_call`, `lsp_session`, `lsp_diagnostics`) and the
x86_64-linux `build` sub-command in `check_and_build_targets` (out of scope for
the aarch64-only hc executable; `check --target=x86_64-linux` and
`build --target=auto` pass).

Known remaining task-92 gaps are recorded in `docs/SELF_HOST.md` §15.
