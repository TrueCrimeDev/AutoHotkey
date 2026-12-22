"""The check command's paths and /Strict, /Timeout and -e. Usage: python tests/test_console_check.py ENGINE."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import unittest

ENGINE = Path(sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-")
              else "bin/AutoHotkey64Console.exe").resolve()

GOOD = 'Print("ran")\n'
BROKEN = "x := (1\n"
TYPO = "Prnt(1)\n"  # A call to a function that does not exist is a warning.


class Fixture(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="ahk-check-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()

    def write(self, name, text=GOOD):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def run_cli(self, *args, stdin="", env=None, timeout=60):
        return subprocess.run([str(ENGINE), *map(str, args)], input=stdin, cwd=self.root,
                              env=dict(os.environ, **(env or {})), capture_output=True, text=True,
                              encoding="utf-8", errors="replace", timeout=timeout,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

    def assert_usage_error(self, hint, *args):
        with self.subTest(args=args):
            r = self.run_cli(*args)
            self.assertEqual((r.returncode, r.stdout), (64, ""), r.stderr)
            self.assertIn(hint, r.stderr)

    @staticmethod
    def records(stream):
        return [json.loads(line) for line in stream.splitlines()]


class CheckPaths(Fixture):
    def files_in(self, r):
        """Names of the files that have a diagnostic, in the order they were reported."""
        return [Path(d["file"]).name for d in self.records(r.stderr)]

    def test_every_file_is_checked(self):
        # Only the first file used to be checked, so this printed CHECK PASS.
        self.write("good.ahk")
        self.write("broken.ahk", BROKEN)
        r = self.run_cli("check", "good.ahk", "broken.ahk")
        self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (1 of 2)\n"), r.stderr)
        self.assertIn("broken.ahk (1) : ==> ", r.stderr)
        self.assertNotIn("ran", r.stdout)

        r = self.run_cli("check", "--diag=json", "good.ahk", "broken.ahk")
        self.assertEqual(r.returncode, 13)
        self.assertEqual(self.records(r.stdout), [{"kind": "check", "status": "fail", "files": 2, "failed": 1}])
        [record] = self.records(r.stderr)
        self.assertEqual((record["severity"], record["code"], record["line"]), ("error", 13, 1))

        self.write("also good.ahk")
        r = self.run_cli("check", "good.ahk", "also good.ahk")
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "CHECK PASS (2 files)\n", ""))

    def test_one_file_reports_as_before(self):
        self.write("good.ahk")
        r = self.run_cli("check", "good.ahk")
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "CHECK PASS\n", ""))
        r = self.run_cli("check", "/Diag=json", "good.ahk")
        self.assertEqual((r.returncode, r.stdout), (0, '{"kind":"check","status":"pass"}\n'))
        self.write("broken.ahk", BROKEN)
        r = self.run_cli("check", "broken.ahk")
        self.assertEqual((r.returncode, r.stdout), (13, ""), r.stderr)

    def test_folder_is_searched_for_scripts(self):
        for name in ("src/b.ahk", "src/a.ahk", "src/z/deep/c.AHK", "src/m/d.ahk"):
            self.write(name, BROKEN)
        for name in ("src/.git/x.ahk", "src/node_modules/x.ahk", "src/notes.txt", "src/old.ahkx"):
            self.write(name, BROKEN)
        for folder in ("src", "src\\", "src/", self.root / "src"):
            with self.subTest(folder=folder):
                r = self.run_cli("check", "--diag=json", folder)
                self.assertEqual(r.returncode, 13)
                # A folder's own files come first, then its subfolders, each in name order.
                self.assertEqual(self.files_in(r), ["a.ahk", "b.ahk", "d.ahk", "c.AHK"])
        # A folder that was named is searched whatever it is called.
        r = self.run_cli("check", "--diag=json", "src/.git")
        self.assertEqual(self.files_in(r), ["x.ahk"])

    def test_junctions_are_not_followed(self):
        import _winapi
        self.write("src/a.ahk")
        try:
            _winapi.CreateJunction(str(self.root), str(self.root / "src" / "loop"))
        except OSError as error:
            self.skipTest(f"cannot create a junction here: {error}")
        self.addCleanup(os.rmdir, self.root / "src" / "loop")
        r = self.run_cli("check", "src")
        self.assertEqual((r.returncode, r.stdout), (0, "CHECK PASS (1 file)\n"), r.stderr)

    def test_wildcards(self):
        # PowerShell and cmd pass these on as they are.
        for name in ("lib/one.ahk", "lib/two.ahk", "lib/sub/three.ahk", "lib/other.txt"):
            self.write(name)
        for pattern, count in (("lib/*.ahk", 2), ("lib\\t*", 1), ("lib/???.ahk", 2)):
            with self.subTest(pattern=pattern):
                r = self.run_cli("check", pattern, "--diag=json")
                self.assertEqual((r.returncode, self.records(r.stdout)[0]["files"]), (0, count), r.stderr)

    def test_overlapping_paths_check_a_file_once(self):
        self.write("lib/a.ahk")
        self.write("lib/b.ahk")
        r = self.run_cli("check", "lib", "lib/a.ahk", "LIB\\B.ahk", self.root / "lib" / "a.ahk", "lib/*.ahk")
        self.assertEqual((r.returncode, r.stdout), (0, "CHECK PASS (2 files)\n"), r.stderr)

    def test_nothing_to_check_is_a_failure(self):
        self.write("good.ahk")
        (self.root / "empty").mkdir()
        for path, message in (("empty", "No .ahk files found."), ("lib/*.ahk", "No .ahk files found."),
                              ("missing.ahk", "Script file not found.")):
            with self.subTest(path=path):
                r = self.run_cli("check", path, "good.ahk")
                self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (1 of 2)\n"))
                self.assertIn(message, r.stderr)
                r = self.run_cli("check", "--diag=json", path, "good.ahk")
                [record] = self.records(r.stderr)
                self.assertEqual((record["message"], record["code"], record["line"]), (message, 13, 0))
        r = self.run_cli("check", "empty")
        self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (1 of 1)\n"))

    def test_results_keep_the_order_of_the_files(self):
        # The files are checked at the same time; the big ones finish last.
        names = [f"f{i:02}.ahk" for i in range(40)]
        for i, name in enumerate(names):
            self.write(name, "; padding\n" * (4000 if i % 7 == 0 else 1) + BROKEN)
        r = self.run_cli("check", "--diag=json", ".")
        self.assertEqual(self.files_in(r), names)
        self.assertEqual(self.records(r.stdout)[0], {"kind": "check", "status": "fail", "files": 40, "failed": 40})

    def test_options_reach_every_file(self):
        self.write("helper.txt", "Helper() => 1\n")
        for name in ("a.ahk", "b.ahk"):
            self.write(name, "Helper()\n")
        r = self.run_cli("check", "--strict", "a.ahk", "b.ahk")
        self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (2 of 2)\n"))
        r = self.run_cli("check", "a.ahk", "b.ahk", "--strict", "/include", "helper.txt", "--crashlog=log.txt")
        self.assertEqual((r.returncode, r.stdout), (0, "CHECK PASS (2 files)\n"), r.stderr)
        self.write("b.ahk", BROKEN)
        self.run_cli("check", "a.ahk", "b.ahk", "--crashlog=log.txt", "--stderrfile=err.txt")
        self.assertRegex((self.root / "log.txt").read_text(encoding="utf-8"), r"\[PARSE\].*b\.ahk")
        self.assertIn("b.ahk (1) : ==> ", (self.root / "err.txt").read_text(encoding="utf-8"))

    def test_text_keeps_its_encoding_and_color(self):
        self.write("é 日本.ahk", 'x := ("ü"\n')
        self.write("good.ahk")
        r = self.run_cli("check", "/ErrorStdOut=UTF-8", "é 日本.ahk", "good.ahk")
        self.assertIn("é 日本.ahk (1) : ==> ", r.stderr)
        self.assertIn('x := ("ü"', r.stderr)
        self.assertNotIn("\x1b[", r.stderr)
        r = self.run_cli("check", "é 日本.ahk", "good.ahk", env={"CLICOLOR_FORCE": "1"})
        self.assertIn("\x1b[31m", r.stderr)

    def test_warnings_sent_to_stdout_stay_there(self):
        self.write("a.ahk", "#Warn All, StdOut\n" + TYPO)
        self.write("b.ahk")
        r = self.run_cli("check", "a.ahk", "b.ahk")
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        self.assertIn("a.ahk (2) : ==> Warning: ", r.stdout)
        self.assertEqual(r.stdout.count("CHECK "), 1)
        self.assertTrue(r.stdout.endswith("CHECK PASS (2 files)\n"), r.stdout)

    def test_mistakes_are_usage_errors(self):
        self.write("good.ahk")
        self.assert_usage_error("Unknown option: --nope", "check", "good.ahk", "--nope")
        self.assert_usage_error("must not be empty", "check", "good.ahk", "")
        self.assert_usage_error("Check stdin (*) on its own", "check", "good.ahk", "*")
        self.assert_usage_error("not both", "check", "-e", GOOD, "good.ahk")
        self.assert_usage_error("not both", "check", "good.ahk", "-e", GOOD)
        self.assert_usage_error("not both", "check", "-e", GOOD, "--", "good.ahk")
        # Everything after -- is a path, even if it looks like an option.
        r = self.run_cli("check", "--", "good.ahk", "--nope")
        self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (1 of 2)\n"))


class Strict(Fixture):
    def test_warnings_fail_only_with_strict(self):
        self.write("typo.ahk", TYPO + "Prnt2(1)\n")
        r = self.run_cli("check", "typo.ahk")
        self.assertEqual((r.returncode, r.stdout), (0, "CHECK PASS\n"))
        r = self.run_cli("check", "--strict", "typo.ahk")
        self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (warnings: 2)\n"))
        self.assertIn("Specifically: Prnt", r.stderr)
        r = self.run_cli("check", "/Strict", "/Diag=json", "typo.ahk")
        self.assertEqual((r.returncode, r.stdout), (13, '{"kind":"check","status":"fail","warnings":2}\n'))
        self.assertEqual([d["severity"] for d in self.records(r.stderr)], ["warning"] * 2)

    def test_only_reported_warnings_count(self):
        self.write("clean.ahk")
        self.write("off.ahk", "#Warn All, Off\n" + TYPO)
        self.write("stdout.ahk", "#Warn All, StdOut\n" + TYPO)
        for name, code in (("clean.ahk", 0), ("off.ahk", 0), ("stdout.ahk", 13)):
            with self.subTest(name=name):
                r = self.run_cli("check", "--strict", name)
                self.assertEqual(r.returncode, code, r.stdout + r.stderr)

    def test_strict_needs_check(self):
        self.write("good.ahk")
        for command in ((), ("run",), ("test",), ("repl",)):
            self.assert_usage_error("/Strict applies only to the check command", *command, "--strict", "good.ahk")


class Timeout(Fixture):
    # Long enough for the engine to start and reach the interesting line on a busy machine.
    # The scripts below never finish by themselves, so all of them are timed out at once. Each
    # run has its own file, because #SingleInstance refuses a second copy of a running script.
    LIMIT = "2.5"
    HANG = 'F() {\n    Loop\n        Sleep(20)\n}\nPrint("start")\nF()\n'
    SCRIPTS = {
        "text": HANG,
        "json": HANG,
        "blocked": 'DllCall("Sleep", "uint", 60000)\n',
        "idle": "Persistent()\n",
        "exiting": "OnExit((*) => Sleep(60000))\nExitApp(3)\n",
        "covered": "x := 1\nLoop\n    Sleep(20)\n",
        "parent": 'p := ProcessPipe(A_AhkPath, ["-e", "Persistent()"])\nPrint(p.PID)\np.Wait()\n',
    }
    COMMANDS = {
        "text": ("test", f"--timeout={LIMIT}", "text.ahk"),
        "json": (f"/Timeout={LIMIT}", "/Diag=json", "test", "json.ahk"),
        "blocked": ("run", f"--timeout={LIMIT}", "blocked.ahk"),
        "idle": ("run", f"--timeout={LIMIT}", "idle.ahk"),
        "exiting": ("run", f"--timeout={LIMIT}", "exiting.ahk"),
        "covered": (f"--timeout={LIMIT}", "--coverage=out.lcov", "--crashlog=log.txt", "covered.ahk"),
        "parent": (f"--timeout={LIMIT}", "parent.ahk"),
    }

    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="ahk-timeout-")
        cls.addClassCleanup(cls.directory.cleanup)
        cls.root = Path(cls.directory.name).resolve()
        for name, source in cls.SCRIPTS.items():
            (cls.root / f"{name}.ahk").write_text(source, encoding="utf-8")
        started = time.monotonic()
        with ThreadPoolExecutor(len(cls.COMMANDS)) as pool:
            runs = {name: pool.submit(cls.run_cli, cls, *args) for name, args in cls.COMMANDS.items()}
            cls.results = {name: run.result() for name, run in runs.items()}
        cls.elapsed = time.monotonic() - started

    def setUp(self):
        pass  # Every test uses the class's directory.

    def test_every_script_was_stopped(self):
        self.assertEqual({name: r.returncode for name, r in self.results.items()},
                         dict.fromkeys(self.COMMANDS, 124))
        self.assertLess(self.elapsed, 30)

    def test_reports_the_line_that_was_running(self):
        r = self.results["text"]
        self.assertEqual(r.stdout, "start\nTEST FAIL (timed out)\n", r.stderr)
        self.assertRegex(r.stderr, r"text\.ahk \([23]\) : ==> Timed out after 2\.5 s\.\n")
        r = self.results["json"]
        [record] = self.records(r.stderr)
        self.assertEqual((record["severity"], record["type"], record["code"]), ("error", "TimeoutError", 124))
        self.assertIn(record["line"], (2, 3))
        self.assertEqual(self.records(r.stdout.split("\n", 1)[1]),
                         [{"kind": "test", "status": "fail", "reason": "timeout"}])

    def test_stops_blocked_idle_and_exiting_scripts(self):
        for name, message in (("blocked", "Timed out after 2.5 s."), ("exiting", "Timed out after 2.5 s."),
                              ("idle", "Timed out after 2.5 s while the script was waiting for events.")):
            with self.subTest(name=name):
                self.assertEqual(self.results[name].stdout, "")
                self.assertIn(message, self.results[name].stderr)

    def test_records_coverage_and_the_crash_log(self):
        self.assertIn("DA:1,1", (self.root / "out.lcov").read_text(encoding="utf-8"))
        self.assertRegex((self.root / "log.txt").read_text(encoding="utf-8"), r"\[EXIT\].* code=124 reason=Timeout")

    def test_ends_processes_that_the_script_was_reading(self):
        pid = self.results["parent"].stdout.strip()
        self.assertRegex(pid, r"^\d+$", self.results["parent"].stderr)
        self.assertEqual(self.run_cli("-e", "Print(ProcessWaitClose(A_Args[1], 5))", pid).stdout, "0\n")

    def test_time_to_read_the_script_counts(self):
        process = subprocess.Popen([str(ENGINE), "--timeout=0.5", "*"], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        try:
            self.assertEqual(process.wait(timeout=20), 124)  # Its stdin is still open.
            self.assertIn(b"before the script started", process.stderr.read())
        finally:
            process.kill()
            process.communicate()

    def test_a_script_that_finishes_is_unaffected(self):
        self.write("exit.ahk", "ExitApp(7)\n")
        self.assertEqual(self.run_cli("--timeout=60", "exit.ahk").returncode, 7)
        self.write("good.ahk")
        r = self.run_cli("test", "--timeout=60", "good.ahk")
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "ran\nTEST PASS\n", ""))

    def test_mistakes_are_usage_errors(self):
        self.write("good.ahk")
        for value in ("", "0", "-1", "abc", "5s", "nan", "inf", "1e9"):
            self.assert_usage_error("/Timeout requires a number of seconds", f"--timeout={value}", "good.ahk")
        for command in ("check", "repl"):
            self.assert_usage_error("/Timeout applies only to the run and test commands", command, "--timeout=5", "good.ahk")


class InlineCode(Fixture):
    def test_code_and_arguments(self):
        for args, expected in (
                (["-e", "Print(1 + 2)"], "3\n"),
                (["-e", 'Print("a  b", "x")'], "a  b\n"),
                (["-e", "Print(A_Args.Length '|' A_Args[1] '|' A_Args[2])", "one", "-e"], "2|one|-e\n"),
                (["-e", "Print(A_Args[1])", "--", "--timeout=1"], "--timeout=1\n"),
                (["-e", "#Requires AutoHotkey v2.1-alpha.40", "-e", "x := 5", "-e", "Print(x)"], "5\n"),
                (["-e", "Print('é 日本 🌍')"], "é 日本 🌍\n"),
                (["-e", "Print(A_ScriptFullPath A_LineNumber)"], "*1\n"),
                (["run", "-e", "Print(1)", "--timeout=30"], "1\n"),
                (["test", "-e", "Print(1)"], "1\nTEST PASS\n"),
                (["check", "-e", "Print(1)"], "CHECK PASS\n")):
            with self.subTest(args=args):
                r = self.run_cli(*args)
                self.assertEqual((r.returncode, r.stdout, r.stderr), (0, expected, ""))

    def test_errors_and_working_directory(self):
        r = self.run_cli("-e", "x := 1", "-e", 'throw ValueError("no")')
        self.assertEqual(r.returncode, 10)
        self.assertIn("* (2) : ==> no", r.stderr)
        self.assertEqual(self.run_cli("-e", "x := (1").returncode, 12)
        self.assertEqual(self.run_cli("check", "-e", "x := (1").returncode, 13)
        r = self.run_cli("check", "--strict", "-e", TYPO)
        self.assertEqual((r.returncode, r.stdout), (13, "CHECK FAIL (warnings: 1)\n"))
        # Relative paths, including #Include, start from the caller's directory.
        self.write("lib/helper.ahk", "Helper() => A_WorkingDir\n")
        r = self.run_cli("-e", "#Include lib\\helper.ahk", "-e", "Print(Helper())")
        self.assertEqual(r.stdout.strip().lower(), str(self.root).lower(), r.stderr)

    def test_stdin_belongs_to_the_script(self):
        r = self.run_cli("-e", 'Print(StrUpper(FileOpen("*", "r").ReadLine()))', stdin="from stdin\n")
        self.assertEqual((r.returncode, r.stdout), (0, "FROM STDIN\n"), r.stderr)
        r = self.run_cli("repl", "-e", "Twice(n) => n * 2", stdin="Twice(21)\n")
        self.assertEqual((r.returncode, r.stdout), (0, "42\n"), r.stderr)

    def test_several_can_run_at_once(self):
        processes = [subprocess.Popen([str(ENGINE), "--headless", "-e", "Sleep(1500)"], stderr=subprocess.PIPE,
                                      creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) for _ in range(3)]
        self.assertEqual([(p.communicate(timeout=30)[1], p.returncode) for p in processes], [(b"", 0)] * 3)

    def test_mistakes_are_usage_errors(self):
        self.assert_usage_error("Expected code after -e", "-e")
        self.assert_usage_error("mcp command does not accept a script", "mcp", "-e", GOOD)


class Capabilities(Fixture):
    def test_features_and_exit_code_are_listed(self):
        info = json.loads(self.run_cli("--capabilities").stdout)
        for feature in ("checkPaths", "checkStrict", "timeout", "inlineCode"):
            self.assertIs(info["features"].get(feature), True, feature)
        self.assertEqual(info["exitCodes"]["timeout"], 124)
        help_text = self.run_cli("--help").stdout
        self.assertTrue(re.search(r"124 timeout", help_text))


if __name__ == "__main__":
    unittest.main()
