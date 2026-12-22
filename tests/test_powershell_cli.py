"""Exercise the ahk shortcut through real PowerShell processes.

Usage: python tests/test_powershell_cli.py [--wrapper tools/ahk.ps1]
Omit --wrapper to check the installed user profiles.
"""
import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

parser = argparse.ArgumentParser()
parser.add_argument("--wrapper", type=Path)
parser.add_argument("--engine", type=Path, help="Use this exact Console executable through the wrapper")
options, remaining = parser.parse_known_args()
if options.engine and not options.wrapper:
    parser.error("--engine requires --wrapper")
ROOT = Path(__file__).resolve().parents[1]


def expected_version():
    """RAW_AHK_VERSION from source/ahkversion.h, read as tests/test_console_cli.py
    reads it, so a version bump needs no test edit. The +Console metadata is kept:
    the `ahk` profile must resolve to this fork's console build, not a plain engine
    of the same upstream version."""
    text = (ROOT / "source/ahkversion.h").read_text(encoding="utf-8")
    return re.search(r'#define RAW_AHK_VERSION "([^"]+)"', text).group(1)


EXPECTED_VERSION = expected_version()
SHELLS = [p for p in (shutil.which("pwsh"),
    str(Path(os.environ["WINDIR"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"))
    if p and Path(p).is_file()]


def quote(value):
    return "'" + str(value).replace("'", "''") + "'"


class PowerShellCliTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # The first Windows PowerShell 5.1 launch on a fresh CI runner can take
        # longer than a case's 12 s (run 39685156323 timed out test_bare_command
        # while every later launch passed), so start each shell once up front.
        if len(SHELLS) > 1:
            with ThreadPoolExecutor(max_workers=len(SHELLS)) as pool:
                list(pool.map(lambda sh: cls.run_ps(sh, "exit 0", timeout=120), SHELLS))
        else:
            for shell in SHELLS:
                cls.run_ps(shell, "exit 0", timeout=120)

    @staticmethod
    def run_ps(shell, command, cwd=None, timeout=12):
        bootstrap = "[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)\n$OutputEncoding = [Text.UTF8Encoding]::new($false)\n"
        args = [shell, "-NoLogo", "-NonInteractive"]
        if options.wrapper:
            args.append("-NoProfile")
            bootstrap += ". " + quote(options.wrapper.resolve()) + "\n"
        encoded = base64.b64encode((bootstrap + command).encode("utf-16le")).decode()
        env = os.environ.copy()
        if options.engine:
            env["AHK_CONSOLE_EXE"] = str(options.engine.resolve())
        return subprocess.run([*args, "-EncodedCommand", encoded], cwd=cwd or ROOT, env=env,
                              capture_output=True, timeout=timeout,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

    def check_batch(self, items):
        """Run (command, expected, code, cwd) across all shells in parallel, then assert on main thread."""
        tasks = [(shell, cmd, exp, code, cwd)
                 for (cmd, exp, code, cwd) in items
                 for shell in SHELLS]
        if len(tasks) > 1:
            workers = min(len(tasks), 4)
            with ThreadPoolExecutor(max_workers=workers) as pool:
                procs = list(pool.map(lambda t: self.run_ps(t[0], t[1], t[4]), tasks))
        else:
            procs = [self.run_ps(t[0], t[1], t[4]) for t in tasks]
        for (shell, command, expected, code, _cwd), p in zip(tasks, procs):
            with self.subTest(shell=Path(shell).name, command=command):
                out = p.stdout.decode("utf-8", "replace").replace("\r", "")
                err = p.stderr.decode("utf-8", "replace")
                self.assertEqual(p.returncode, code, out + err)
                self.assertIn(expected, out + err)

    def check_all(self, command, expected, code=0, cwd=None):
        self.check_batch([(command, expected, code, cwd)])

    def test_bare_command(self):
        self.check_all("ahk", "AutoHotkey v" + EXPECTED_VERSION)

    def test_help_spellings(self):
        # Start one shell per version. Each spelling still runs a fresh engine
        # and must produce its own help text and successful native exit code.
        self.check_all("""
foreach ($flag in 'help', '-h', '--h', '-help', '--help') {
    $helpText = ahk $flag 2>&1
    if ($LASTEXITCODE -ne 0 -or !($helpText -match 'Usage:')) {
        throw "ahk $flag returned $LASTEXITCODE with output $helpText"
    }
}
'All help spellings passed'
""", "All help spellings passed")

    def test_run_without_script_reports_usage(self):
        self.check_all("ahk run; exit $LASTEXITCODE", "script", 64)

    def test_missing_script_is_visible(self):
        self.check_all("ahk ./missing-cli-probe-792628.ahk; exit $LASTEXITCODE",
                       "not found", 12)

    def test_script_and_run_alias_preserve_arguments(self):
        with tempfile.TemporaryDirectory(prefix="ahk-cli-shell-") as td:
            script = Path(td) / "argument demo.ahk"
            script.write_text('#SingleInstance Off\nfor arg in A_Args\n    Print(arg)\nExitApp(7)\n', encoding="utf-8")
            # Use each shell's native quoting rules; Windows PowerShell 5.1
            # requires literal escaping for quotes and empty native arguments.
            setup = "$nativeArgs = @('two words', '--help', 'quote\"inside', '')\n"
            setup += "if ($PSVersionTable.PSVersion.Major -lt 7) { $nativeArgs = @('two words', '--help', 'quote\\\"inside', '\"\"') }\n"
            self.check_batch([
                (setup + "ahk " + prefix + quote(script.name) + " @nativeArgs; exit $LASTEXITCODE",
                 'two words\n--help\nquote"inside\n\n', 7, td)
                for prefix in ("", "run ")
            ])

    def test_check_and_test_modes(self):
        with tempfile.TemporaryDirectory(prefix="ahk-cli-shell-") as td:
            script = Path(td) / "safe.ahk"
            script.write_text('#SingleInstance Off\nPrint("script ran")\n', encoding="utf-8")
            self.check_batch([
                ("ahk check /Diag=json " + quote(script), '"status":"pass"', 0, None),
                ("ahk test " + quote(script), "script ran", 0, None),
            ])

    def test_pipeline_repl_receives_input_and_returns_json(self):
        command = "'40+2' | ahk repl /Diag=json | ConvertFrom-Json | ForEach-Object { 'RESULT=' + $_.value }"
        self.check_all(command, "RESULT=42")

    def test_pipeline_unicode_roundtrip(self):
        command = "'\"日本語 😀\"' | ahk repl /Diag=json | ConvertFrom-Json | ForEach-Object { 'RESULT=' + $_.value }"
        self.check_all(command, "RESULT=日本語 😀")

    def test_mcp_stdio_survives_wrapper(self):
        request = json.dumps({"jsonrpc":"2.0", "id":1, "method":"ping"})
        self.check_all(quote(request) + " | ahk mcp | ConvertFrom-Json | ForEach-Object { 'ID=' + $_.id }", "ID=1")

    def test_unknown_option_is_visible(self):
        self.check_all("ahk --not-a-real-option; exit $LASTEXITCODE", "Unknown option", 64)


if __name__ == "__main__":
    unittest.main(argv=[__file__, *remaining])
