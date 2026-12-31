# CLI differential fixtures (H compiler)

The CLI scenarios live as embedded fixtures in `tests/selfhost/run_cli_checks.py` so
each case is generated in a fresh temporary directory on both sides and compared
byte-for-byte. No extra standalone fixture files are required.

Task-91 (CLI phase 2b) added five differential scenarios on top of task-88:

- `explain_full` (all-code/topic database, `--json`, `--list`, bad/unknown queries)
- `doc_impl` (impl/method symbols, cross-line `fn`, markdown/json/`--out`)
- `tour_basic` (`--list`, `--self-test`, bad lesson, interactive skip/quit/check)
- `test_mode_args` (`run --test-mode -- args`, `build --test-mode` runner args,
  test stdout/panic capture, reference-compatible `test --` rejection, `--backend=native`)
- `project_path_dependency` (path dependency, lockfile, project check/run, version mismatch)

Run with:

```sh
python3 tests/selfhost/run_cli_checks.py \
  --reference /tmp/hbuild1419rel/hydrogen \
  --candidate /tmp/hc91_fix2
```

Current result: **34 passed, 5 failed, 39 total**. Remaining scenarios are task-89
(`mcp_session`, `mcp_tools_call`, `lsp_session`, `lsp_diagnostics`) and the
x86_64-linux `build` sub-command in `check_and_build_targets` (out of scope for
the aarch64-only hc executable; `check --target=x86_64-linux` and
`build --target=auto` pass).

Known remaining task-91 feature gaps are recorded in `docs/SELF_HOST.md` §14
(full fmt token/parser layout, `[ffi]` project fields, explicit-file project
dependency loading, cache hash layout in `.hydrogen/run|test`, and full doc
symbol kinds).
