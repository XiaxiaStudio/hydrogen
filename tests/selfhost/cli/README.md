# CLI differential fixtures (H compiler)

The CLI scenarios live as embedded fixtures in `tests/selfhost/run_cli_checks.py` so
each case is generated in a fresh temporary directory on both sides and compared
byte-for-byte. No extra standalone fixture files are required.

Task-91 added `explain_full`, `doc_impl`, `tour_basic`, `test_mode_args`,
`project_path_dependency`. Task-92 added `fmt_full`, `test_imported_blocks`,
`project_explicit_dependency`. Task-93 added:

- `ffi_link_abi` (`--ffi-abi` / `--ffi-abi=` override, `--link m --link stdc++`,
  invalid ABI spec/kind and unknown `-lfoo` diagnostics)
- `ffi_project_abi` (project `[ffi] includes/libs` and `[ffi.abi]` applied to
  `run`/`check`, explicit and no-argument entry)
- `test_diamond_imports` (diamond import dedup and root-first test order, plus
  `run --test-mode`)
- `project_git_lock_commit` (lock commit reused while config rev is unchanged,
  new rev checked out when config changes, program output matched)

New compiler fixtures under `tests/selfhost/hc/`: `ffi_prod_abi` (positive:
`--ffi-abi atoi=u32 --link m --link stdc++`) and
`negative/ffi_abi_conflict` (ABI conflict diagnostic) and
`negative/ffi_link_unknown` (`--link -lfoo` diagnostic).

Run with:

```sh
python3 tests/selfhost/run_cli_checks.py \
  --reference /tmp/hbuild1421rel/hydrogen \
  --candidate /tmp/hc93_fix2
```

Current result: **41 passed, 5 failed, 46 total**. Remaining scenarios are task-89
(`mcp_session`, `mcp_tools_call`, `lsp_session`, `lsp_diagnostics`) and the
x86_64-linux `build` sub-command in `check_and_build_targets` (out of scope for
the aarch64-only hc executable; `check --target=x86_64-linux` and
`build --target=auto` pass).

Known remaining task-93 gaps are recorded in `docs/SELF_HOST.md` §16.
