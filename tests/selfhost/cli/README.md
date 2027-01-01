# CLI differential fixtures (H compiler)

The CLI scenarios live as embedded fixtures in `tests/selfhost/run_cli_checks.py` so
each case is generated in a fresh temporary directory on both sides and compared
byte-for-byte. No extra standalone fixture files are required.

Task-91 added `explain_full`, `doc_impl`, `tour_basic`, `test_mode_args`,
`project_path_dependency`. Task-92 added `fmt_full`, `test_imported_blocks`,
`project_explicit_dependency`. Task-93 added `ffi_link_abi`, `ffi_project_abi`,
`test_diamond_imports`, `project_git_lock_commit`.

Task-89 implements `hydrogen mcp` in the H compiler; the existing `mcp_session`
and `mcp_tools_call` scenarios now pass unchanged (19 JSON-RPC requests covering
initialize, ping, tools/list, resources/list, tools/call, unknown method and the
canonical JSON formatting of all 8 tools).

Run with:

```sh
python3 tests/selfhost/run_cli_checks.py \
  --reference /tmp/hbuild1422rel/hydrogen \
  --candidate /tmp/hc89_fix2
```

Current result: **43 passed, 3 failed, 46 total**. Remaining scenarios are
`lsp_session` / `lsp_diagnostics` (task-94) and the x86_64-linux `build`
sub-command in `check_and_build_targets` (out of scope for the aarch64-only hc
executable; `check --target=x86_64-linux` and `build --target=auto` pass).

Known remaining task-89 gaps are recorded in `docs/SELF_HOST.md` §17.
