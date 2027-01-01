# CLI differential fixtures (H compiler)

The CLI scenarios live as embedded fixtures in `tests/selfhost/run_cli_checks.py` so
each case is generated in a fresh temporary directory on both sides and compared
byte-for-byte. No extra standalone fixture files are required.

Task-91 added `explain_full`, `doc_impl`, `tour_basic`, `test_mode_args`,
`project_path_dependency`. Task-92 added `fmt_full`, `test_imported_blocks`,
`project_explicit_dependency`. Task-93 added `ffi_link_abi`, `ffi_project_abi`,
`test_diamond_imports`, `project_git_lock_commit`. Task-89 made `mcp_session` and
`mcp_tools_call` pass. Task-94 makes `lsp_session` and `lsp_diagnostics` pass
(Content-Length framing, initialize/tools capabilities, shutdown/exit, didOpen
diagnostics).

Run with:

```sh
python3 tests/selfhost/run_cli_checks.py \
  --reference /tmp/hbuild1423rel/hydrogen \
  --candidate /tmp/hc94_fix2
```

Current result: **45 passed, 1 failed, 46 total**. The only remaining CLI scenario
is the x86_64-linux `build` sub-command in `check_and_build_targets` (out of scope
for the aarch64-only hc executable; `check --target=x86_64-linux` and
`build --target=auto` pass).

Extended LSP semantic-completion/rename scope is still incomplete; see
`docs/SELF_HOST.md` §18.
