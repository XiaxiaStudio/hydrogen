#!/usr/bin/env python3
"""Offline, reproducible Agent evaluation runner for Hydrogen (H).

This runner measures whether a coding agent can complete small, deterministic
H tasks using only the repository documentation (AGENTS.md, docs/llm/*) and a
per-task `task.md`.  It has no network, LLM, or third-party dependencies: only
the Python standard library and an existing `hydrogen` compiler binary.

Quick reference
---------------
    python3 tests/agent_eval/run_agent_eval.py --list
    python3 tests/agent_eval/run_agent_eval.py --reference
    python3 tests/agent_eval/run_agent_eval.py --reference --task print-format
    python3 tests/agent_eval/run_agent_eval.py --reference --json > baseline.json
    python3 tests/agent_eval/run_agent_eval.py --solution-dir DIR
    python3 tests/agent_eval/run_agent_eval.py --task panic-errors \\
        --solution-dir /path/to/agent-workspace

Candidate lookup (`--solution-dir DIR`)
---------------------------------------
For each selected task the first existing file wins:

    DIR/<task_id>/main.hydro
    DIR/<task_id>.hydro
    DIR/main.hydro          (only when exactly one task is selected)

The candidate is copied to the task's entry path (`solution_path`, default
`main.hydro`) inside a fresh temporary workspace, next to the task's `setup/`
files and any `copy_from_repo` entries.  Nothing is written to the repository
(use `--keep-work` to keep the temporary workspaces for debugging).

Task layout (`tests/agent_eval/tasks/<id>/`)
--------------------------------------------
    task.md              Chinese task statement handed to the agent
    task.json            metadata (see below)
    expected.out         byte-exact expected stdout (golden)
    solution/main.hydro  reference solution (used by --reference)
    setup/               optional: files copied into the workspace root

`task.json` fields
------------------
Required:
    id             string, must match the directory name
    title          short human-readable title
    mode           "run" | "test" | "check"
    timeout        per-task timeout in seconds (default 10)
Optional (extensions used by special tasks):
    args           array of program arguments passed after `--`  (default [])
    stdin          string piped to stdin, or null                  (default null)
    stdin_file     path (relative to the task dir) whose bytes are piped to
                   stdin; takes precedence over `stdin`           (default null)
    env            object of extra environment variables           (default {})
    expect_exit    expected process exit code                      (default 0)
    expect_stderr  null, a substring, or an array of substrings that must all
                   appear in stderr                                (default null)
    expect_stdout  unused; stdout is always compared byte-for-byte with
                   `expected.out`
    flags          extra compiler flags inserted before `--`      (default [])
    command        override the compiler arguments.  Tokens may contain
                   `{file}` (entry path) and `{args}` (expanded to the program
                   arguments).  Default: `run {file}` / `test {file}` /
                   `check {file}` depending on `mode`.  Use e.g. `["run"]` for
                   project mode (nearest hydrogen.toml) or `["test", "tests"]`
                   for a provided test directory.                  (default null)
    compile_check  path (relative to the workspace) passed to
                   `hydrogen check` to compute the `compile_ok` field for
                   metrics such as first-pass compile rate.  Default: the
                   entry file itself; for `test` tasks with provided tests use
                   e.g. `"tests/verify.hydro"` so the import of the candidate
                   module is type-checked too.  Ignored in `check` mode (the
                   task's own check run is the compile result).   (default null)
    solution_path  where the candidate file is placed in the workspace
                   (default "main.hydro")
    copy_from_repo array of repo-relative paths (files/dirs) copied into the
                   workspace, e.g. `["stdlib/regex.hydro"]` or
                   `["stdlib/gfx"]`                                     (default [])
    requires       array of environment requirements; the task is SKIPPED (not
                   failed) when one is missing.  Known values: "gcc" (gcc in
                   PATH), "c_headers" (/usr/include/{string,math,stdlib}.h).
                                                                     (default [])

Invocation construction
-----------------------
    [compiler] + expand(command) + flags + (["--"] + args if args and "{args}"
    not in command)

`mode` selects the default command: run -> `run {file}`, test -> `test {file}`,
check -> `check {file}`.

Task outcome
------------
A task PASSES when the process exits with `expect_exit` within the timeout,
stdout equals `expected.out` byte-for-byte, and every `expect_stderr` substring
is present.  Compilation errors are ordinary failures (non-zero exit and/or
stdout mismatch).

Exit codes: 0 = no failures, 1 = at least one task failed, 2 = usage or
configuration error.
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
TASKS_DIR = SCRIPT_DIR / "tasks"
DEFAULT_COMPILER = REPO_ROOT / "build" / "hydrogen"

EXIT_OK = 0
EXIT_FAIL = 1
EXIT_USAGE = 2

DEFAULT_COMMANDS = {
    "run": ["run", "{file}"],
    "test": ["test", "{file}"],
    "check": ["check", "{file}"],
}

VALID_MODES = set(DEFAULT_COMMANDS)

# Defaults for optional task.json fields.
TASK_DEFAULTS = {
    "args": [],
    "stdin": None,
    "stdin_file": None,
    "env": {},
    "expect_exit": 0,
    "expect_stderr": None,
    "flags": [],
    "command": None,
    "compile_check": None,
    "solution_path": "main.hydro",
    "copy_from_repo": [],
    "requires": [],
    "timeout": 10,
}

STDERR_EXCERPT_CHARS = 1200
DIFF_LINE_CHARS = 240


class UsageError(Exception):
    """Bad CLI arguments or invalid task configuration (exit code 2)."""


class TaskConfigError(Exception):
    """A task directory is malformed."""


# ---------------------------------------------------------------------------
# Requirements (for optional environment-dependent tasks)
# ---------------------------------------------------------------------------

def check_requirement(name: str) -> tuple[bool, str]:
    """Return (available, reason_if_missing) for one `requires` entry."""
    if name == "gcc":
        if shutil.which("gcc") is None:
            return False, "requirement 'gcc' not satisfied: gcc not found in PATH"
        return True, ""
    if name == "c_headers":
        needed = [
            "/usr/include/string.h",
            "/usr/include/math.h",
            "/usr/include/stdlib.h",
        ]
        missing = [p for p in needed if not Path(p).exists()]
        if missing:
            return False, "requirement 'c_headers' not satisfied: missing " + ", ".join(missing)
        return True, ""
    raise TaskConfigError(f"unknown requirement {name!r} (known: gcc, c_headers)")


# ---------------------------------------------------------------------------
# Task loading / discovery
# ---------------------------------------------------------------------------

def discover_task_dirs() -> list[Path]:
    if not TASKS_DIR.is_dir():
        return []
    dirs = []
    for entry in sorted(TASKS_DIR.iterdir(), key=lambda p: p.name):
        if entry.is_dir() and not entry.name.startswith(".") and (entry / "task.json").is_file():
            dirs.append(entry)
    return dirs


def load_task(task_dir: Path) -> dict:
    """Load and validate one task.  Raises TaskConfigError on bad metadata."""
    meta_path = task_dir / "task.json"
    try:
        raw = json.loads(meta_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise TaskConfigError(f"{meta_path}: cannot parse task.json: {exc}") from exc
    if not isinstance(raw, dict):
        raise TaskConfigError(f"{meta_path}: task.json must contain a JSON object")

    meta = dict(TASK_DEFAULTS)
    meta.update(raw)

    task_id = meta.get("id")
    if not isinstance(task_id, str) or not task_id:
        raise TaskConfigError(f"{meta_path}: 'id' must be a non-empty string")
    if task_id != task_dir.name:
        raise TaskConfigError(
            f"{meta_path}: 'id' ({task_id!r}) must match the directory name ({task_dir.name!r})"
        )
    if not isinstance(meta.get("title"), str) or not meta["title"]:
        raise TaskConfigError(f"{meta_path}: 'title' must be a non-empty string")
    if meta["mode"] not in VALID_MODES:
        raise TaskConfigError(
            f"{meta_path}: 'mode' must be one of {sorted(VALID_MODES)}, got {meta['mode']!r}"
        )
    if not isinstance(meta["timeout"], (int, float)) or meta["timeout"] <= 0:
        raise TaskConfigError(f"{meta_path}: 'timeout' must be a positive number")
    if not isinstance(meta["args"], list) or not all(isinstance(a, str) for a in meta["args"]):
        raise TaskConfigError(f"{meta_path}: 'args' must be an array of strings")
    if meta["stdin"] is not None and not isinstance(meta["stdin"], str):
        raise TaskConfigError(f"{meta_path}: 'stdin' must be a string or null")
    if meta["stdin_file"] is not None and not isinstance(meta["stdin_file"], str):
        raise TaskConfigError(f"{meta_path}: 'stdin_file' must be a string or null")
    if not isinstance(meta["env"], dict) or not all(
        isinstance(k, str) and isinstance(v, str) for k, v in meta["env"].items()
    ):
        raise TaskConfigError(f"{meta_path}: 'env' must be an object of string values")
    if not isinstance(meta["expect_exit"], int) or isinstance(meta["expect_exit"], bool):
        raise TaskConfigError(f"{meta_path}: 'expect_exit' must be an integer")
    if meta["expect_stderr"] is not None:
        if isinstance(meta["expect_stderr"], str):
            pass
        elif isinstance(meta["expect_stderr"], list) and all(
            isinstance(s, str) for s in meta["expect_stderr"]
        ):
            pass
        else:
            raise TaskConfigError(
                f"{meta_path}: 'expect_stderr' must be null, a string, or an array of strings"
            )
    if not isinstance(meta["flags"], list) or not all(isinstance(f, str) for f in meta["flags"]):
        raise TaskConfigError(f"{meta_path}: 'flags' must be an array of strings")
    if meta["command"] is not None and (
        not isinstance(meta["command"], list)
        or not meta["command"]
        or not all(isinstance(c, str) for c in meta["command"])
    ):
        raise TaskConfigError(f"{meta_path}: 'command' must be null or a non-empty array of strings")
    if meta["compile_check"] is not None:
        if not isinstance(meta["compile_check"], str) or not meta["compile_check"]:
            raise TaskConfigError(f"{meta_path}: 'compile_check' must be null or a non-empty string")
        cc = Path(meta["compile_check"])
        if cc.is_absolute() or ".." in cc.parts:
            raise TaskConfigError(f"{meta_path}: 'compile_check' must stay inside the workspace")
    if not isinstance(meta["solution_path"], str) or not meta["solution_path"]:
        raise TaskConfigError(f"{meta_path}: 'solution_path' must be a non-empty string")
    if Path(meta["solution_path"]).is_absolute() or ".." in Path(meta["solution_path"]).parts:
        raise TaskConfigError(f"{meta_path}: 'solution_path' must stay inside the workspace")
    if not isinstance(meta["copy_from_repo"], list) or not all(
        isinstance(p, str) for p in meta["copy_from_repo"]
    ):
        raise TaskConfigError(f"{meta_path}: 'copy_from_repo' must be an array of strings")
    if not isinstance(meta["requires"], list) or not all(
        isinstance(r, str) for r in meta["requires"]
    ):
        raise TaskConfigError(f"{meta_path}: 'requires' must be an array of strings")
    for req in meta["requires"]:
        # Validate known requirement names eagerly so typos are configuration
        # errors rather than silent skips.
        check_requirement(req)

    task_dir = task_dir.resolve()
    meta["task_dir"] = task_dir
    meta["expected_out_path"] = task_dir / "expected.out"
    meta["reference_path"] = task_dir / "solution" / "main.hydro"
    meta["task_md_path"] = task_dir / "task.md"
    meta["setup_dir"] = task_dir / "setup"

    if not meta["reference_path"].is_file():
        raise TaskConfigError(f"{meta_path}: missing reference solution {meta['reference_path']}")
    if not meta["task_md_path"].is_file():
        raise TaskConfigError(f"{meta_path}: missing {meta['task_md_path']}")
    for rel in meta["copy_from_repo"]:
        rel_path = Path(rel)
        if rel_path.is_absolute() or ".." in rel_path.parts:
            raise TaskConfigError(f"{meta_path}: copy_from_repo entry {rel!r} must be repo-relative")
        if not (REPO_ROOT / rel_path).exists():
            raise TaskConfigError(
                f"{meta_path}: copy_from_repo entry {rel!r} does not exist under {REPO_ROOT}"
            )
    return meta


def load_all_tasks() -> list[dict]:
    tasks = []
    for task_dir in discover_task_dirs():
        tasks.append(load_task(task_dir))
    return tasks


def select_tasks(all_tasks: list[dict], task_ids: list[str] | None) -> list[dict]:
    if not task_ids:
        return all_tasks
    wanted: list[str] = []
    for raw in task_ids:
        for piece in raw.split(","):
            piece = piece.strip()
            if piece and piece not in wanted:
                wanted.append(piece)
    known = {t["id"] for t in all_tasks}
    unknown = [t for t in wanted if t not in known]
    if unknown:
        raise UsageError(
            "unknown task id(s): " + ", ".join(unknown) + "\nknown tasks: " + ", ".join(sorted(known))
        )
    if not wanted:
        raise UsageError("--task was given but no task id was provided")
    return [t for t in all_tasks if t["id"] in wanted]


# ---------------------------------------------------------------------------
# Command construction
# ---------------------------------------------------------------------------

def build_command(task: dict, compiler: Path, entry: str, source_path: Path) -> tuple[list[str], bool]:
    """Return (argv, uses_placeholder_args).

    `entry` is the workspace-relative path of the candidate file.
    """
    args = task["args"]
    if task["command"] is not None:
        command = task["command"]
    else:
        command = DEFAULT_COMMANDS[task["mode"]]

    uses_placeholder_args = False
    expanded: list[str] = []
    for token in command:
        if token == "{args}":
            uses_placeholder_args = True
            expanded.extend(args)
        elif "{args}" in token:
            uses_placeholder_args = True
            expanded.append(token.replace("{args}", " ".join(args)))
        elif "{file}" in token:
            expanded.append(token.replace("{file}", entry))
        else:
            expanded.append(token)

    argv = [str(compiler)] + expanded + list(task["flags"])

    if args and not uses_placeholder_args:
        argv += ["--"] + args

    return argv, uses_placeholder_args


# ---------------------------------------------------------------------------
# Comparison helpers
# ---------------------------------------------------------------------------

def decode(data: bytes) -> str:
    return data.decode("utf-8", errors="replace")


def clip(text: str, limit: int) -> str:
    if len(text) <= limit:
        return text
    return text[:limit] + f"... <{len(text) - limit} more chars>"


def expected_stderr_list(task: dict) -> list[str]:
    if task["expect_stderr"] is None:
        return []
    if isinstance(task["expect_stderr"], str):
        return [task["expect_stderr"]]
    return list(task["expect_stderr"])


def describe_stdout_diff(expected: bytes, actual: bytes) -> list[str]:
    """Human-readable summary of the first byte mismatch in stdout."""
    lines: list[str] = []
    exp_text = decode(expected)
    act_text = decode(actual)
    exp_lines = exp_text.splitlines()
    act_lines = act_text.splitlines()
    exp_bytes_lines = expected.splitlines()
    act_bytes_lines = actual.splitlines()

    # First differing byte.
    limit = min(len(expected), len(actual))
    diff_at = limit
    for i in range(limit):
        if expected[i] != actual[i]:
            diff_at = i
            break
    line_no = expected[:diff_at].count(b"\n")
    lines.append(
        f"stdout mismatch at byte {diff_at} (line {line_no + 1}); "
        f"expected {len(expected)} bytes/{len(exp_bytes_lines)} lines, "
        f"got {len(actual)} bytes/{len(act_bytes_lines)} lines"
    )

    def line_at(blines: list[bytes], text_lines: list[str], idx: int) -> str:
        if idx < len(text_lines):
            return f"line {idx + 1}: {clip(repr(text_lines[idx]), DIFF_LINE_CHARS)}"
        return f"line {idx + 1}: <end of output>"

    lines.append("  expected " + line_at(exp_bytes_lines, exp_lines, line_no))
    lines.append("  actual   " + line_at(act_bytes_lines, act_lines, line_no))
    return lines


def stderr_matches(task: dict, stderr_bytes: bytes) -> tuple[bool, list[str]]:
    stderr_text = decode(stderr_bytes)
    missing = [needle for needle in expected_stderr_list(task) if needle not in stderr_text]
    return (not missing), missing


# ---------------------------------------------------------------------------
# Workspace preparation and execution
# ---------------------------------------------------------------------------

def find_candidate(solution_dir: Path, task_id: str, single: bool) -> Path | None:
    candidates = [
        solution_dir / task_id / "main.hydro",
        solution_dir / f"{task_id}.hydro",
    ]
    if single:
        candidates.append(solution_dir / "main.hydro")
    for path in candidates:
        if path.is_file():
            return path
    return None


def prepare_workspace(task: dict, candidate: Path, keep_work: bool) -> Path:
    work = Path(tempfile.mkdtemp(prefix=f"hydrogen-agent-eval-{task['id']}-"))
    try:
        setup_dir = task["setup_dir"]
        if setup_dir.is_dir():
            shutil.copytree(setup_dir, work, dirs_exist_ok=True)
        for rel in task["copy_from_repo"]:
            src = REPO_ROOT / rel
            dst = work / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if src.is_dir():
                shutil.copytree(src, dst, dirs_exist_ok=True)
            else:
                shutil.copy2(src, dst)
        entry = work / task["solution_path"]
        entry.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(candidate, entry)
    except Exception:
        shutil.rmtree(work, ignore_errors=True)
        raise
    return work


def load_stdin(task: dict) -> bytes | None:
    if task["stdin_file"] is not None:
        data = (task["task_dir"] / task["stdin_file"]).read_bytes()
        return data
    if task["stdin"] is not None:
        return task["stdin"].encode("utf-8")
    return None


def run_process(
    argv: list[str],
    cwd: Path,
    timeout: float,
    stdin_bytes: bytes | None,
    extra_env: dict[str, str],
) -> dict:
    env = os.environ.copy()
    env.update(extra_env)
    started = time.monotonic()
    proc = subprocess.Popen(
        argv,
        cwd=str(cwd),
        stdin=subprocess.PIPE if stdin_bytes is not None else subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
        start_new_session=True,
    )
    timed_out = False
    try:
        if stdin_bytes is not None:
            out, err = proc.communicate(input=stdin_bytes, timeout=timeout)
        else:
            out, err = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        timed_out = True
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            try:
                proc.kill()
            except ProcessLookupError:
                pass
        out, err = proc.communicate()
    duration = time.monotonic() - started
    return {
        "exit_code": proc.returncode,
        "timed_out": timed_out,
        "stdout": out,
        "stderr": err,
        "duration_s": round(duration, 3),
    }


def evaluate_task(
    task: dict,
    compiler: Path,
    source: Path | None,
    timeout_override: float | None,
    update_expected: bool,
    keep_work: bool,
) -> dict:
    """Run one task and return its result record (never raises for task failure)."""
    result = {
        "id": task["id"],
        "title": task["title"],
        "mode": task["mode"],
        "status": "fail",
        "reason": "",
        "duration_s": 0.0,
        "source": str(source) if source is not None else None,
        "workdir": None,
        "command": None,
        "expected_exit": task["expect_exit"],
        "exit_code": None,
        "timed_out": False,
        "exit_ok": False,
        "stdout_ok": False,
        "stderr_ok": False,
        "expected_stderr": task["expect_stderr"],
        "expected_updated": False,
        "details": None,
        "timeout_s": timeout_override if timeout_override is not None else task["timeout"],
        "compile_ok": None,
        "compile_exit_code": None,
        "compile_command": None,
    }

    # Environment requirements.
    for req in task["requires"]:
        available, why = check_requirement(req)
        if not available:
            result["status"] = "skip"
            result["reason"] = why
            return result

    if source is None or not source.is_file():
        result["reason"] = "candidate solution not found in --solution-dir"
        return result

    expected_path: Path = task["expected_out_path"]
    if not expected_path.is_file() and not update_expected:
        result["reason"] = f"missing expected output file {expected_path}"
        return result
    expected_stdout = expected_path.read_bytes() if expected_path.is_file() else None

    work = prepare_workspace(task, source, keep_work)
    entry = task["solution_path"]
    argv, _ = build_command(task, compiler, entry, source)
    timeout = timeout_override if timeout_override is not None else float(task["timeout"])
    stdin_bytes = load_stdin(task)

    try:
        run = run_process(argv, work, timeout, stdin_bytes, task["env"])
        if task["mode"] == "check":
            # In check mode the task's own invocation is the front-end check.
            compile_ok = (not run["timed_out"]) and run["exit_code"] == 0
            compile_exit = run["exit_code"]
            compile_argv: list[str] | None = argv
        else:
            check_target = task["compile_check"] or entry
            compile_argv = [str(compiler), "check", check_target] + list(task["flags"])
            check_timeout = min(max(timeout, 10.0), 30.0)
            chk = run_process(compile_argv, work, check_timeout, None, task["env"])
            compile_ok = (not chk["timed_out"]) and chk["exit_code"] == 0
            compile_exit = chk["exit_code"]
    finally:
        if keep_work:
            result["workdir"] = str(work)
        else:
            shutil.rmtree(work, ignore_errors=True)

    result["command"] = argv
    result["duration_s"] = run["duration_s"]
    result["exit_code"] = run["exit_code"]
    result["timed_out"] = run["timed_out"]
    result["compile_ok"] = compile_ok
    result["compile_exit_code"] = compile_exit
    result["compile_command"] = compile_argv

    stdout = run["stdout"]
    stderr = run["stderr"]
    details: dict = {}

    if run["timed_out"]:
        result["reason"] = f"timed out after {timeout:g}s"
        details["stdout_excerpt"] = clip(decode(stdout), STDERR_EXCERPT_CHARS)
        details["stderr_excerpt"] = clip(decode(stderr), STDERR_EXCERPT_CHARS)
        result["details"] = details
        return result

    exit_ok = run["exit_code"] == task["expect_exit"]
    result["exit_ok"] = exit_ok

    stderr_ok, missing_stderr = stderr_matches(task, stderr)
    result["stderr_ok"] = stderr_ok

    if update_expected:
        # Authoring aid: only regenerate goldens when exit/stderr already match;
        # the caller must still review the new expected.out against task.md.
        if exit_ok and stderr_ok:
            old = expected_stdout if expected_stdout is not None else b""
            if old != stdout:
                expected_path.write_bytes(stdout)
                result["expected_updated"] = True
            result["stdout_ok"] = True
            result["status"] = "pass"
            result["reason"] = ""
            return result
        # Fall through to normal failure reporting without updating the golden.
        result["stdout_ok"] = expected_stdout is not None and expected_stdout == stdout
        details["stdout_diff"] = describe_stdout_diff(expected_stdout or b"", stdout)
        reasons = []
        if not exit_ok:
            reasons.append(
                f"exit code expected {task['expect_exit']}, got {run['exit_code']}"
            )
        if not stderr_ok:
            reasons.append("stderr missing expected substring(s): " + " | ".join(missing_stderr))
        result["reason"] = "; ".join(reasons)
        details["stdout_excerpt"] = clip(decode(stdout), STDERR_EXCERPT_CHARS)
        details["stderr_excerpt"] = clip(decode(stderr), STDERR_EXCERPT_CHARS)
        result["details"] = details
        return result

    stdout_ok = expected_stdout is not None and expected_stdout == stdout
    result["stdout_ok"] = stdout_ok

    failures: list[str] = []
    if not exit_ok:
        failures.append(f"exit code expected {task['expect_exit']}, got {run['exit_code']}")
    if not stdout_ok:
        failures.append("stdout mismatch")
        details["stdout_diff"] = describe_stdout_diff(expected_stdout or b"", stdout)
    if not stderr_ok:
        failures.append("stderr missing expected substring(s): " + " | ".join(missing_stderr))

    if not failures:
        result["status"] = "pass"
        result["reason"] = ""
        return result

    result["reason"] = "; ".join(failures)
    if stdout or stderr:
        details["stdout_excerpt"] = clip(decode(stdout), STDERR_EXCERPT_CHARS)
        details["stderr_excerpt"] = clip(decode(stderr), STDERR_EXCERPT_CHARS)
    result["details"] = details
    return result


# ---------------------------------------------------------------------------
# Reporting
# ---------------------------------------------------------------------------

def print_human_report(payload: dict) -> None:
    out = sys.stdout
    mode = payload["mode"]
    if mode == "reference":
        print(f"Hydrogen Agent Eval — reference solutions ({len(payload['tasks'])} tasks)", file=out)
    else:
        print(
            f"Hydrogen Agent Eval — candidate solutions from {payload['solution_dir']} "
            f"({len(payload['tasks'])} tasks)",
            file=out,
        )
    print(f"compiler: {payload['compiler']['path']} [{payload['compiler']['version']}]", file=out)
    print("", file=out)

    for item in payload["tasks"]:
        status = item["status"].upper()
        line = f"[{status:4}] {item['id']} ({item['mode']}, {item['duration_s']:.2f}s)"
        if item["status"] == "skip":
            line += f" — {item['reason']}"
        print(line, file=out)
        if item["status"] == "fail":
            print(f"       reason: {item['reason']}", file=out)
            details = item.get("details") or {}
            if item.get("compile_ok") is False:
                print(
                    "       compile check: FAILED ("
                    + " ".join(item.get("compile_command") or [])
                    + ")",
                    file=out,
                )
            for text in details.get("stdout_diff", []) or []:
                print(f"       {text}", file=out)
            if item.get("command"):
                print("       command: " + " ".join(item["command"]), file=out)
            if details.get("stdout_excerpt") and not details.get("stdout_diff"):
                print("       stdout: " + clip(repr(details["stdout_excerpt"]), 600), file=out)
            if details.get("stderr_excerpt"):
                print("       stderr: " + clip(repr(details["stderr_excerpt"]), 600), file=out)
            if item.get("workdir"):
                print(f"       workdir kept: {item['workdir']}", file=out)
        if item.get("expected_updated"):
            print("       NOTE: expected.out updated by --update-expected (review it!)", file=out)

    summary = payload["summary"]
    print("", file=out)
    compile_note = ""
    if summary.get("compile_checked"):
        compile_note = (
            f"; compile check: {summary['compile_passed']}/{summary['compile_checked']} passed"
        )
    print(
        f"SUMMARY: {summary['passed']} passed, {summary['failed']} failed, "
        f"{summary['skipped']} skipped, {summary['total']} total "
        f"({summary['duration_s']:.2f}s{compile_note})",
        file=out,
    )
    if payload["mode"] == "reference" and summary["failed"] == 0:
        print("reference baseline: all runnable tasks passed", file=out)


def json_payload(
    mode: str,
    compiler: Path,
    compiler_version: str,
    solution_dir: str | None,
    task_filter: list[str] | None,
    timeout_override: float | None,
    results: list[dict],
    started_at: str,
    repo_info: dict,
) -> dict:
    passed = sum(1 for r in results if r["status"] == "pass")
    failed = sum(1 for r in results if r["status"] == "fail")
    skipped = sum(1 for r in results if r["status"] == "skip")
    compile_checked = sum(1 for r in results if r.get("compile_ok") is not None)
    compile_passed = sum(1 for r in results if r.get("compile_ok") is True)
    duration = round(sum(r["duration_s"] for r in results), 3)
    payload = {
        "tool": "run_agent_eval.py",
        "schema_version": 1,
        "generated_at": started_at,
        "mode": mode,
        "compiler": {"path": str(compiler), "version": compiler_version},
        "solution_dir": solution_dir,
        "task_filter": task_filter,
        "timeout_override_s": timeout_override,
        "repo": repo_info,
        "summary": {
            "total": len(results),
            "passed": passed,
            "failed": failed,
            "skipped": skipped,
            "compile_checked": compile_checked,
            "compile_passed": compile_passed,
            "duration_s": duration,
        },
        "tasks": results,
    }
    return payload


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="run_agent_eval.py",
        description="Offline, reproducible Agent evaluation runner for Hydrogen (H).",
        epilog=__doc__.split("Quick reference", 1)[0].strip(),
    )
    parser.add_argument(
        "--compiler",
        metavar="PATH",
        help="hydrogen compiler binary (default: $HYDROGEN_BIN or <repo>/build/hydrogen)",
    )
    parser.add_argument(
        "--reference",
        action="store_true",
        help="validate every task's reference solution in solution/main.hydro",
    )
    parser.add_argument(
        "--solution-dir",
        metavar="DIR",
        help="evaluate candidate answers found at DIR/<task_id>/main.hydro or DIR/<task_id>.hydro",
    )
    parser.add_argument(
        "--task",
        action="append",
        metavar="ID",
        help="only run the given task id (repeatable, comma-separated accepted)",
    )
    parser.add_argument(
        "--list",
        action="store_true",
        help="list tasks and exit (combine with --json for machine-readable output)",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="print the full result as a JSON document on stdout (no human report)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        metavar="N",
        help="override the per-task timeout in seconds (default: each task.json timeout)",
    )
    parser.add_argument(
        "--keep-work",
        action="store_true",
        help="keep temporary task workspaces for debugging and print their paths",
    )
    parser.add_argument(
        "--update-expected",
        action="store_true",
        help="authoring aid: with --reference, rewrite expected.out from the reference run "
        "(exit code and stderr checks must already pass; review the generated golden!)",
    )
    args = parser.parse_args(argv)

    if args.list:
        if args.reference or args.solution_dir or args.update_expected:
            raise UsageError("--list cannot be combined with --reference/--solution-dir/--update-expected")
        return args

    if args.reference and args.solution_dir:
        raise UsageError("choose one of --reference or --solution-dir")
    if not args.reference and not args.solution_dir:
        raise UsageError("either --reference or --solution-dir DIR is required (or use --list)")
    if args.update_expected and not args.reference:
        raise UsageError("--update-expected requires --reference")
    if args.timeout is not None and args.timeout <= 0:
        raise UsageError("--timeout must be a positive number")
    if args.solution_dir and not Path(args.solution_dir).is_dir():
        raise UsageError(f"--solution-dir {args.solution_dir!r} is not a directory")
    return args


def resolve_compiler(args: argparse.Namespace) -> Path:
    raw = args.compiler or os.environ.get("HYDROGEN_BIN") or str(DEFAULT_COMPILER)
    path = Path(raw).expanduser()
    if not path.is_absolute():
        path = (Path.cwd() / path).resolve()
    if not path.is_file():
        raise UsageError(f"compiler not found: {path}")
    if not os.access(path, os.X_OK):
        raise UsageError(f"compiler is not executable: {path}")
    return path


def probe_compiler(compiler: Path) -> str:
    try:
        proc = subprocess.run(
            [str(compiler), "version"],
            capture_output=True,
            timeout=10,
            text=True,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise UsageError(f"cannot run compiler {compiler}: {exc}") from exc
    version = (proc.stdout or proc.stderr or "").strip().splitlines()
    return version[0] if version else "unknown"


def repo_info() -> dict:
    info = {"root": str(REPO_ROOT), "git_commit": None, "dirty": None}
    try:
        commit = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "--short", "HEAD"],
            capture_output=True,
            timeout=10,
            text=True,
        )
        if commit.returncode == 0:
            info["git_commit"] = commit.stdout.strip()
        status = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "status", "--porcelain"],
            capture_output=True,
            timeout=10,
            text=True,
        )
        if status.returncode == 0:
            info["dirty"] = bool(status.stdout.strip())
    except (OSError, subprocess.TimeoutExpired):
        pass
    return info


def list_tasks(tasks: list[dict], as_json: bool) -> None:
    if as_json:
        rows = []
        for t in tasks:
            rows.append(
                {
                    "id": t["id"],
                    "title": t["title"],
                    "mode": t["mode"],
                    "timeout": t["timeout"],
                    "args": t["args"],
                    "flags": t["flags"],
                    "command": t["command"],
                    "requires": t["requires"],
                    "has_setup": t["setup_dir"].is_dir(),
                    "copy_from_repo": t["copy_from_repo"],
                }
            )
        print(json.dumps(rows, ensure_ascii=False, indent=2))
        return
    print(f"{len(tasks)} tasks in {TASKS_DIR}")
    for t in tasks:
        extras = []
        if t["requires"]:
            extras.append("requires=" + ",".join(t["requires"]))
        if t["args"]:
            extras.append("args=" + " ".join(t["args"]))
        if t["flags"]:
            extras.append("flags=" + " ".join(t["flags"]))
        if t["command"]:
            extras.append("command=" + " ".join(t["command"]))
        if t["setup_dir"].is_dir():
            extras.append("setup")
        if t["copy_from_repo"]:
            extras.append("copy_from_repo=" + ",".join(t["copy_from_repo"]))
        suffix = ("  [" + "; ".join(extras) + "]") if extras else ""
        print(f"{t['id']:<22} {t['mode']:<5} {t['title']}{suffix}")


def main(argv: list[str] | None = None) -> int:
    try:
        args = parse_args(sys.argv[1:] if argv is None else argv)
    except UsageError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return EXIT_USAGE
    except SystemExit as exc:
        return int(exc.code) if isinstance(exc.code, int) else EXIT_USAGE

    try:
        all_tasks = load_all_tasks()
    except TaskConfigError as exc:
        print(f"task configuration error: {exc}", file=sys.stderr)
        return EXIT_USAGE

    if args.list:
        list_tasks(all_tasks, args.json)
        return EXIT_OK

    try:
        selected = select_tasks(all_tasks, args.task)
    except UsageError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return EXIT_USAGE
    if not selected:
        print(f"error: no tasks found under {TASKS_DIR}", file=sys.stderr)
        return EXIT_USAGE

    try:
        compiler = resolve_compiler(args)
    except UsageError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return EXIT_USAGE
    compiler_version = probe_compiler(compiler)

    mode = "reference" if args.reference else "solution"
    started_at = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat()
    solution_dir: Path | None = None
    if args.solution_dir:
        solution_dir = Path(args.solution_dir).expanduser().resolve()
        if not solution_dir.is_dir():
            print(f"error: --solution-dir {solution_dir} is not a directory", file=sys.stderr)
            return EXIT_USAGE

    task_filter: list[str] = []
    if args.task:
        for raw in args.task:
            for piece in raw.split(","):
                if piece.strip():
                    task_filter.append(piece.strip())

    results: list[dict] = []
    single = len(selected) == 1
    for task in selected:
        if mode == "reference":
            source: Path | None = task["reference_path"]
        else:
            assert solution_dir is not None
            source = find_candidate(solution_dir, task["id"], single)
        try:
            result = evaluate_task(
                task,
                compiler,
                source,
                args.timeout,
                args.update_expected,
                args.keep_work,
            )
        except TaskConfigError as exc:
            print(f"task configuration error: {exc}", file=sys.stderr)
            return EXIT_USAGE
        results.append(result)

    payload = json_payload(
        mode,
        compiler,
        compiler_version,
        str(solution_dir) if solution_dir is not None else None,
        task_filter or None,
        args.timeout,
        results,
        started_at,
        repo_info(),
    )

    if args.json:
        print(json.dumps(payload, ensure_ascii=False, indent=2))
    else:
        print_human_report(payload)

    if payload["summary"]["failed"] > 0:
        return EXIT_FAIL
    # All selected tasks skipped is not a baseline pass for --reference.
    if payload["summary"]["passed"] == 0 and payload["summary"]["skipped"] > 0:
        if not args.json:
            print("error: every selected task was skipped; no task was actually verified", file=sys.stderr)
        return EXIT_FAIL
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main())
