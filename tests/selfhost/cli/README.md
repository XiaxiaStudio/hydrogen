# CLI differential fixtures (H compiler)

The CLI scenarios live as embedded fixtures in `tests/selfhost/run_cli_checks.py` so
each case is generated in a fresh temporary directory on both sides and compared
byte-for-byte. No extra standalone fixture files are required.

Task-88 (CLI phase 2) coverage now passing against the 1.4.18 reference:

- `fmt_check_and_write`, `fmt_syntax_error`, `fmt_directory`
- `explain`, `doc`, `doc_out_and_errors`
- `doctor`, `project_doctor`
- `new_templates`, `new_invalid_template`, `init_project`
- `test_blocks`, `test_directory`, `project_commands`

Run with:

```sh
python3 tests/selfhost/run_cli_checks.py \
  --reference /tmp/hbuild1418rel/hydrogen \
  --candidate /tmp/hc88_fix2
```

Current result: **29 passed, 5 failed, 34 total**. Remaining scenarios are task-89
(`mcp_session`, `mcp_tools_call`, `lsp_session`, `lsp_diagnostics`) and the
x86_64-linux `build` sub-command in `check_and_build_targets` (out of scope for
the aarch64-only hc executable; `check --target=x86_64-linux` and
`build --target=auto` pass).
