"""Run the release's native regression gate. Usage: python tests/run_console_gate.py [--jobs N] ENGINE."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
# A Python suite that exits 77 did not run, e.g. test_debugger_fatal.py on an engine without the
# fix it checks. (Engine suites are not read this way: qa/run.ahk exits with its failure count.)
# That is a skip locally, but under CI (CI=true) the engine was just built from this tree, so a
# skip means the suite's guard no longer recognizes it, and the gate fails.
SKIPPED = 77
# Launch slowest suites first so they never sit in the tail of the worker pool; results are
# still printed in the canonical `suites` list order for deterministic, readable logs.
PRIORITY_SUITES = (
    "test_powershell_cli.py",
    "test_runtime_regressions.py",
    "test_qa_runner.py",
    "test_mcp_protocol.py",
    "test_debugger_fatal.py",
    "test_process_mcp_regressions.py",
    "test_console_repl.py",
    "test_console_check.py",
    "test_console_cli.py",
    "test_console_trace.py",
    "test_debugger_property_data.py",
)


def suite_name(command):
    return next((Path(part).name for part in command[1:] if part.endswith((".py", ".ahk"))),
                Path(command[0]).name)


def default_jobs():
    env_val = os.environ.get("AHK_GATE_JOBS", "").strip()
    if env_val:
        try:
            n = int(env_val)
            if n >= 1:
                return n
        except ValueError:
            pass
        print(f"Invalid AHK_GATE_JOBS: {env_val!r}", file=sys.stderr)
        raise SystemExit(2)
    return max(1, min(os.cpu_count() or 4, 6))


def run_suite(command, env=None):
    child = subprocess.Popen(command, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    try:
        output, _ = child.communicate(timeout=180)
        return command, child.returncode, output.decode("utf-8", "replace"), False
    except subprocess.TimeoutExpired:
        if os.name == "nt":
            subprocess.run(["taskkill", "/PID", str(child.pid), "/T", "/F"],
                           capture_output=True, timeout=10)
        else:
            child.kill()
        child.wait(timeout=10)
        return command, None, "", True


def launch_priority(command):
    # Distinguish qa/run.ahk (heaviest) from tests/run.ahk (fast).
    if command[-1] == str(ROOT / "qa/run.ahk"):
        return 0
    try:
        return PRIORITY_SUITES.index(suite_name(command)) + 1
    except ValueError:
        return len(PRIORITY_SUITES) + 1


def main():
    parser = argparse.ArgumentParser(description="Run the release's native regression gate.")
    parser.add_argument("engine", help="Path to AutoHotkey console executable")
    parser.add_argument("-j", "--jobs", type=int, default=None,
                        help="Concurrent suite workers (default: AHK_GATE_JOBS or min(CPUs, 6))")
    args = parser.parse_args()
    jobs = default_jobs() if args.jobs is None else args.jobs
    if jobs < 1:
        print("--jobs must be >= 1", file=sys.stderr)
        return 2
    engine = Path(args.engine).resolve()
    if not engine.is_file():
        print(f"Engine does not exist: {engine}", file=sys.stderr)
        return 2
    suites = [
        [str(engine), "/Headless", "/ErrorStdOut", str(ROOT / "qa/run.ahk")],
        *[[str(engine), "test", "/Headless", str(ROOT / "tests" / suite)] for suite in (
            "test_eval.ahk", "test_eval_gated.ahk"
        )],
        [str(engine), "test", "/Headless", "/Eval", str(ROOT / "tests/test_eval_flag.ahk")],
        *[[sys.executable, str(ROOT / "tests" / suite), str(engine)] for suite in (
            "test_qa_runner.py", "test_console_cli.py", "test_console_check.py", "test_console_repl.py", "test_mcp_protocol.py",
            "test_console_trace.py", "test_console_coverage.py", "test_runtime_regressions.py",
            "test_process_mcp_regressions.py", "test_debugger_fatal.py", "test_debugger_property_data.py", "test_debugger_eval.py",
            "test_vscode_matcher.py"
        )],
        [str(engine), "test", "/Headless", str(ROOT / "tests/run.ahk")],
    ]
    if os.name == "nt" and engine.stem.lower().endswith("console"):
        suites.append([sys.executable, str(ROOT / "tests/test_powershell_cli.py"),
                       "--wrapper", str(ROOT / "tools/ahk.ps1"), "--engine", str(engine)])
    failures = 0
    skipped = []
    strict = os.environ.get("CI", "").lower() == "true"

    workers = min(jobs, len(suites))
    if workers == 1:
        results = [run_suite(cmd) for cmd in suites]
    else:
        # Cap nested qa/run.ahk child workers when running suites concurrently so
        # Windows process creation doesn't oversubscribe on smaller CI runners.
        qa_env = None
        if not os.environ.get("AHK_QA_JOBS"):
            qa_env = os.environ.copy()
            qa_env["AHK_QA_JOBS"] = str(max(2, min(6, (os.cpu_count() or 4) // 2)))
        order = sorted((launch_priority(cmd), i) for i, cmd in enumerate(suites))
        futures = [None] * len(suites)
        with ThreadPoolExecutor(max_workers=workers) as pool:
            for priority, idx in order:
                env = qa_env if priority == 0 else None
                futures[idx] = pool.submit(run_suite, suites[idx], env)
            results = [f.result() for f in futures]

    for command, code, output, timed_out in results:
        print("Running: " + subprocess.list2cmdline(command), flush=True)
        if timed_out:
            print("FAIL: suite exceeded 180 seconds", file=sys.stderr)
            failures += 1
            continue
        print(output, end="", flush=True)
        skip = code == SKIPPED and command[0] == sys.executable
        if skip and not strict:
            print(f"SKIP: {suite_name(command)} did not run (exit {SKIPPED}); its reason is above",
                  flush=True)
            skipped.append(suite_name(command))
        elif skip:
            print(f"FAIL: {suite_name(command)} skipped under CI (exit {SKIPPED}); the engine built "
                  "here must carry what the suite checks", file=sys.stderr)
            failures += 1
        elif code:
            print(f"FAIL: suite exited {code}", file=sys.stderr)
            failures += 1
    summary = f"Console gate: {len(suites) - failures - len(skipped)}/{len(suites)} suites passed"
    if skipped:
        summary += f", {len(skipped)} skipped ({', '.join(skipped)})"
    print(summary, flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
