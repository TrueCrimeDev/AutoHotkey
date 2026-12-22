"""Syntax-check every .ahk file in the repo with the engine's `check` command.

Usage: python tools/check_all.py ENGINE [--jobs N] [PATH...]

Each file is parsed in its own throwaway process (parse has side effects such
as hotkey registration, so nothing is loaded into a long-lived engine).
Failures are printed as `file:line:col: message`; under GitHub Actions they
are also emitted as `::error` annotations. Exit status is the number of
failing files, capped at 1 for shells.

Skipped: dot-directories (.git, .claude, .history, .kilo, .vscode, ...), any
directory holding its own `.git` entry (a nested worktree or clone), the
SKIP_DIRS below, and everything in tests/ except the single-process suite.
A fresh checkout (CI) has no script in a dot-directory except the hooks'
fixture .claude/hooks/test-hooks-gui.ahk, which was always skipped, so these
rules only drop local agent worktrees and editor history.
"""

import argparse
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Directories that hold scratch, build output, or scripts that are
# deliberately invalid (crash-log and parse-error fixtures). Dot-directories
# are skipped by skipped_name() below.
SKIP_DIRS = {"node_modules", "temp", "out", "drafts", "logs",
             "bin", "bin_debug", "bin_dev", "bin_harness", "bin_review", "tmp", "fixtures"}
SKIP_PREFIXES = ("build",)
# tests/ holds mostly hand-run fixtures; only the single-process suite is checked.
CHECKED_TEST_FILES = ("run.ahk", "Test.ahk")


def skipped_name(name):
    return name.startswith(".") or name in SKIP_DIRS or name.startswith(SKIP_PREFIXES)


def allowed_root(path):
    """Check ancestors once per explicit input, including nested worktrees."""
    if not path.is_relative_to(ROOT) or ROOT / "tests" in path.parents:
        return False
    directory = ROOT
    for part in path.relative_to(ROOT).parts:
        directory = directory / part
        if skipped_name(part) or os.path.lexists(directory / ".git"):
            return False
    return True


def wanted(name, in_tests):
    if in_tests:
        return name in CHECKED_TEST_FILES or name.endswith(".test.ahk")
    return name.lower().endswith(".ahk")


def contains_git(names):
    # Match the former .git filesystem check on case-insensitive Windows.
    if os.name == "nt":
        return any(name.lower() == ".git" for name in names)
    return ".git" in names


def collect(roots):
    """Every wanted .ahk file under roots, without descending into skipped directories."""
    tests = ROOT / "tests"
    found = set()
    visited = set()
    for root in roots:
        if root.is_file():
            if wanted(root.name, root.parent == tests) and allowed_root(root.parent):
                found.add(root)
            continue
        if root in visited or not allowed_root(root):
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            here = Path(dirpath)
            # os.walk already enumerated these names. A .git file indicates a
            # worktree, a directory indicates a separate clone.
            if here in visited or (here != ROOT and (contains_git(dirnames) or contains_git(filenames))):
                dirnames.clear()
                continue
            visited.add(here)
            in_tests = here == tests
            if in_tests:
                dirnames.clear()
            else:
                dirnames[:] = [d for d in dirnames if not skipped_name(d)]
            found.update(here / f for f in filenames if wanted(f, in_tests))
    return sorted(found)


def check(engine, path):
    command = [str(engine), "/Headless", "/Diag=json", "check", str(path)]
    try:
        run = subprocess.run(command, capture_output=True, text=True, encoding="utf-8",
                             errors="replace", timeout=30, cwd=ROOT,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    except subprocess.TimeoutExpired:
        return path, [{"file": str(path), "line": 0, "column": 0, "message": "check timed out"}]
    if run.returncode == 0:
        return path, []
    diagnostics = []
    for line in run.stderr.splitlines():
        try:
            item = json.loads(line)
        except ValueError:
            continue
        if item.get("kind") == "diagnostic":
            diagnostics.append(item)
    if not diagnostics:
        diagnostics.append({"file": str(path), "line": 0, "column": 0,
                            "message": f"check exited {run.returncode}: {run.stderr.strip()[:200]}"})
    return path, diagnostics


def default_jobs():
    env_val = os.environ.get("AHK_CHECK_JOBS", "").strip()
    if env_val:
        try:
            n = int(env_val)
            if n >= 1:
                return n
        except ValueError:
            pass
        print(f"Invalid AHK_CHECK_JOBS: {env_val!r}", file=sys.stderr)
        raise SystemExit(2)
    return max(1, min(os.cpu_count() or 4, 16))


def main():
    parser = argparse.ArgumentParser(description="Syntax-check every .ahk file in the repo.")
    parser.add_argument("engine", help="Path to AutoHotkey console executable")
    parser.add_argument("paths", nargs="*", help="Optional files/directories to scan")
    parser.add_argument("-j", "--jobs", type=int, default=None,
                        help="Concurrent check workers (default: AHK_CHECK_JOBS or min(CPUs, 16))")
    args = parser.parse_intermixed_args()
    jobs = default_jobs() if args.jobs is None else args.jobs
    if jobs < 1:
        print("--jobs must be >= 1", file=sys.stderr)
        return 2
    engine = Path(args.engine).resolve()
    if not engine.is_file():
        print(f"Engine does not exist: {engine}", file=sys.stderr)
        return 2
    roots = [Path(p).resolve() for p in args.paths] or [ROOT]
    files = collect(roots)
    if not files:
        print("check_all: no .ahk files found", file=sys.stderr)
        return 2

    on_actions = os.environ.get("GITHUB_ACTIONS") == "true"
    failures = 0
    with ThreadPoolExecutor(max_workers=min(jobs, len(files))) as pool:
        for path, diagnostics in pool.map(lambda p: check(engine, p), files):
            if not diagnostics:
                continue
            failures += 1
            rel = path.relative_to(ROOT).as_posix()
            for item in diagnostics:
                file = item.get("file") or rel
                try:
                    file = Path(file).resolve().relative_to(ROOT).as_posix()
                except ValueError:
                    pass
                message = item.get("message", "")
                if item.get("extra"):
                    message += f" ({item['extra']})"
                print(f"{file}:{item.get('line', 0)}:{item.get('column', 0)}: {message}")
                if on_actions:
                    print(f"::error file={file},line={item.get('line', 0)},col={item.get('column', 0)}"
                          f",title=check::{message}")
    print(f"check_all: {len(files) - failures}/{len(files)} files parse", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
