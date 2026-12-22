"""Console CLI regressions. Usage: python tests/test_console_cli.py [AutoHotkey.exe]."""
import ctypes
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest

from console_version import expected_version

EXE = Path(sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-")
           else "bin/AutoHotkey64.exe").resolve()

ROOT = Path(__file__).resolve().parent.parent
EXPECTED_VERSION = expected_version()

# Every option spelling ParseCmdLineArgs (source/AutoHotkey.cpp) accepts, written with
# the value syntax --help shows for it. Derived from the parser by hand: a spelling the
# parser gains belongs here and in the help text. parser_option_literals() reads the
# parser itself, so one that reaches the parser without help text still fails.
HELP_SPELLINGS = (
    "run", "check", "test", "repl", "mcp",
    "--help", "help", "-h", "--h", "-help", "/help", "/?",
    "--version", "/version", "--capabilities",
    "/Headless", "--headless",
    "/Diag[=text|json]", "--diag[=text|json]",
    "/ErrorStdOut[=encoding]", "/ErrorStdOut:color", "nocolor",
    "/Strict", "--strict", "/Timeout=seconds", "--timeout=seconds", "-e code",
    "/Trace[=text|json]", "--trace[=text|json]",
    "/Eval", "--eval",
    "/Debug[=host[:port]|stdio]",
    "/CrashLog=path", "--crashlog=path",
    "/StdErrFile=path", "--stderrfile=path",
    "/Coverage=path", "--coverage=path",
    "/include file", "/CPnnn", "/force", "/restart", "/script", "--",
    "/Check", "--check", "/Test", "--test", "/validate", "/iLib file",
)


def parser_option_literals():
    """Every /switch and --option literal that ParseCmdLineArgs compares an argument
    against, read from source/AutoHotkey.cpp, so an option added to the parser without
    help text fails test_help_covers_every_parser_literal."""
    text = (ROOT / "source/AutoHotkey.cpp").read_text(encoding="utf-8")
    # The definition (signature, then "{" on its own line), not the prototype near the top.
    definition = re.search(r"^ResultType ParseCmdLineArgs\(.*\)\n\{", text, re.M)
    body = text[definition.start():]
    body = body[:body.index("\n}\n")]
    return sorted(set(re.findall(r'_tcsn?i?cmp\(param, _T\("([/-][^"]*)"\)', body)))


class ConsoleCliTests(unittest.TestCase):
    def run_cli(self, *args, stdin="", cwd=None):
        return subprocess.run([str(EXE), *map(str, args)], input=stdin,
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=8, cwd=cwd,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

    def test_help_exits_without_loading_a_script(self):
        r = self.run_cli("--help")
        self.assertEqual(r.returncode, 0, r.stderr)
        for word in ("Usage:", "check", "test", "repl", "mcp", "--version", "--capabilities"):
            self.assertIn(word, r.stdout)
        self.assertEqual(r.stderr, "")

    def test_help_lists_every_parser_option(self):
        r = self.run_cli("--help")
        self.assertEqual(r.returncode, 0, r.stderr)
        missing = [spelling for spelling in HELP_SPELLINGS if spelling not in r.stdout]
        self.assertEqual(missing, [], "--help omits option spellings the parser accepts")

    def test_help_covers_every_parser_literal(self):
        literals = parser_option_literals()
        self.assertGreaterEqual(len(literals), 30, literals)
        r = self.run_cli("--help")
        self.assertEqual(r.returncode, 0, r.stderr)
        missing = [literal for literal in literals if literal not in r.stdout]
        self.assertEqual(missing, [], "ParseCmdLineArgs accepts these but --help does not list them")

    def test_version_reports_build_identity(self):
        r = self.run_cli("--version")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(EXPECTED_VERSION, r.stdout)
        for word in ("revision=", "compiler=", "architecture="):
            self.assertIn(word, r.stdout)

    def test_help_aliases_and_explicit_run(self):
        for alias in ("help", "-h", "--h", "-help"):
            r = self.run_cli(alias)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("Usage:", r.stdout)
        for args in (("run",), ("run", "/Headless"), ("/Headless", "run"),
                     ("run", ""), ("run", "--", ""), ("--", "")):
            r = self.run_cli(*args)
            self.assertEqual(r.returncode, 64, r.stderr)
            self.assertIn("script filename", r.stderr)
        with tempfile.TemporaryDirectory(prefix="ahk-run-") as td:
            script = Path(td) / "args.ahk"
            script.write_text('for arg in A_Args\n    Print(arg)\n', encoding="utf-8")
            r = self.run_cli("/Headless", "run", script, "--help", "two words", "")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.splitlines(), ["--help", "two words", ""])

    def test_capabilities_are_machine_readable(self):
        r = self.run_cli("--capabilities")
        self.assertEqual(r.returncode, 0, r.stderr)
        info = json.loads(r.stdout)
        self.assertEqual(info["kind"], "capabilities")
        self.assertEqual(info["schema"], 1)
        self.assertEqual(info["version"], EXPECTED_VERSION)
        self.assertRegex(info["build"]["revision"], r"^(?:[0-9a-f]{7,40}(?:-dirty)?|unknown)$")
        self.assertTrue(info["build"]["compiler"])
        self.assertIn(info["build"]["architecture"], ("x64", "x86", "arm64"))
        self.assertTrue({"check", "test", "repl", "mcp"} <= set(info["commands"]))
        self.assertEqual(info["mcp"]["protocolVersions"], ["2025-06-18", "2024-11-05"])
        self.assertEqual(r.stderr, "")

    def test_usage_errors_are_actionable(self):
        for args, hint in ((["check"], "script"), (["--diag=bad"], "diag"),
                           (["--unknown"], "unknown"), (["/include"], "include"),
                           (["/CrashLog="], "CrashLog"), (["/ErrorStdOut=bad"], "encoding")):
            with self.subTest(args=args):
                r = self.run_cli(*args)
                self.assertEqual(r.returncode, 64, r.stderr)
                self.assertIn(hint.lower(), r.stderr.lower())
                self.assertIn("--help", r.stderr)
                self.assertEqual(r.stdout, "")

    def test_test_mode_keeps_explicit_exit_codes(self):
        with tempfile.TemporaryDirectory(prefix="ahk-cli-") as td:
            script = Path(td, "exit.ahk")
            for code in (0, 7, 14):
                script.write_text(f"Exit({code})\n", encoding="utf-8")
                for flag in ("test", "/Test", "--test"):
                    for diag in ("text", "json"):
                        with self.subTest(code=code, flag=flag, diag=diag):
                            r = self.run_cli(flag, f"/Diag={diag}", script)
                            self.assertEqual(r.returncode, code, r.stdout + r.stderr)
                            status = "fail" if code else "pass"
                            if diag == "json":
                                self.assertEqual(json.loads(r.stdout), {"kind": "test", "status": status})
                            else:
                                self.assertEqual(r.stdout.strip(), "TEST " + status.upper())
            script.write_text("ExitApp(14)\n", encoding="utf-8")
            r = self.run_cli("test", script)
            self.assertEqual((r.returncode, r.stdout), (14, ""))

    def test_parse_only_flags_cannot_skip_execution_commands(self):
        with tempfile.TemporaryDirectory(prefix="ahk-cli-") as td:
            script = Path(td, "marker.ahk")
            script.write_text('Print("RAN")\nExitApp(14)\n', encoding="utf-8")
            for option in (("/validate",), ("/iLib", "unused.txt")):
                for verb in ("run", "test", "--test", "repl", "mcp"):
                    files = () if verb == "mcp" else (script,)
                    for args in ((*option, verb), (verb, *option)):
                        with self.subTest(args=args):
                            r = self.run_cli(*args, *files)
                            self.assertEqual(r.returncode, 64, r.stdout + r.stderr)
                            self.assertIn("/validate", r.stderr)
                            self.assertEqual(r.stdout, "")
                r = self.run_cli(*option, script)
                self.assertEqual((r.returncode, r.stdout), (0, ""))
                r = self.run_cli(*option, "check", script)
                self.assertEqual((r.returncode, r.stdout.strip()), (0, "CHECK PASS"))
            r = self.run_cli("test", script, "/validate")
            self.assertEqual((r.returncode, r.stdout.strip()), (14, "RAN"))

    def test_flags_before_verb_and_script_arguments(self):
        with tempfile.TemporaryDirectory(prefix="ahk-cli-") as td:
            script = Path(td) / "args.ahk"
            script.write_text('for arg in A_Args\n    Print(arg)\n', encoding="utf-8")
            r = self.run_cli("/Headless", "/Diag=json", "check", script)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(json.loads(r.stdout)["status"], "pass")
            r = self.run_cli("/Headless", script, "--help", "check", "--version")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.splitlines(), ["--help", "check", "--version"])
        r = self.run_cli("/Headless", "repl", "/Diag=json", stdin="6*7\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)["value"], "42")

    def test_end_of_options_allows_command_named_script(self):
        with tempfile.TemporaryDirectory(prefix="ahk-cli-") as td:
            Path(td, "check").write_text('Print("script")\n', encoding="utf-8")
            r = self.run_cli("/Headless", "--", "check", cwd=td)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), "script")

    @unittest.skipUnless(os.name == "nt", "Windows version resources")
    def test_file_and_product_versions_match_cli(self):
        version = ctypes.WinDLL("version", use_last_error=True)
        version.GetFileVersionInfoSizeW.argtypes = [ctypes.c_wchar_p, ctypes.c_void_p]
        version.GetFileVersionInfoW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p]
        version.VerQueryValueW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p,
                                         ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint)]
        size = version.GetFileVersionInfoSizeW(str(EXE), None)
        self.assertGreater(size, 0)
        buf = ctypes.create_string_buffer(size)
        self.assertTrue(version.GetFileVersionInfoW(str(EXE), 0, size, buf))
        ptr, length = ctypes.c_void_p(), ctypes.c_uint()
        self.assertTrue(version.VerQueryValueW(buf, "\\", ctypes.byref(ptr), ctypes.byref(length)))
        fields = struct.unpack("13I", ctypes.string_at(ptr, 52))
        raw = json.loads(self.run_cli("--capabilities").stdout)["version"]
        self.assertEqual(raw, EXPECTED_VERSION)
        major, minor, alpha = map(int, re.fullmatch(r"(\d+)\.(\d+)-alpha\.(\d+)\+Console", raw).groups())
        for name, (ms, ls) in (("FileVersion", fields[2:4]), ("ProductVersion", fields[4:6])):
            with self.subTest(field=name):
                self.assertEqual((ms >> 16, ms & 65535, ls >> 16, ls & 65535), (major, minor, 0, alpha))
                key = "\\StringFileInfo\\040904b0\\" + name
                self.assertTrue(version.VerQueryValueW(buf, key, ctypes.byref(ptr), ctypes.byref(length)))
                self.assertEqual(ctypes.wstring_at(ptr), raw)


if __name__ == "__main__":
    unittest.main()
