"""Console runtime boundary regressions. Usage: python tests/test_runtime_regressions.py ENGINE"""
import base64
import json
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import unittest
import xml.etree.ElementTree as ET


ENGINE = Path(sys.argv.pop(1)).resolve()
CREATE_NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
# Schema-2 diagnostic record fields, in emission order.
DIAG_KEYS = ["kind", "format", "schema", "severity", "type", "code", "message", "extra",
             "what", "file", "line", "column", "source", "stack"]
# Longer than every former fixed buffer: the 16384-character field cap and the
# 87298-character text report. Built in-script by StrReplace over a zero-padded number.
LONG_MESSAGE = "0123456789" * 30720  # 300 KB
LONG_EXTRA = "abcdefghij" * 10240  # 100 KB
LONG_MESSAGE_EXPR = 'StrReplace(Format("{:030720}", 0), "0", "0123456789")'
LONG_EXTRA_EXPR = 'StrReplace(Format("{:010240}", 0), "0", "abcdefghij")'


def packets(data):
    result = []
    while data:
        header, separator, rest = data.partition(b"\0")
        if not separator or not header.isdigit():
            raise AssertionError(f"Invalid DBGp length header: {header[:80]!r}")
        size = int(header)
        if len(rest) <= size or rest[size] != 0:
            raise AssertionError("Incomplete DBGp packet")
        result.append(ET.fromstring(rest[:size]))
        data = rest[size + 1:]
    return result


class DebugSession:
    def __init__(self, script):
        self.process = subprocess.Popen(
            [str(ENGINE), "/Headless", "/Debug=stdio", str(script)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            creationflags=CREATE_NO_WINDOW)
        self.output = queue.Queue()
        self.errors = queue.Queue()
        self.threads = [threading.Thread(target=self.read_output, daemon=True),
                        threading.Thread(target=self.read_errors, daemon=True)]
        for thread in self.threads:
            thread.start()

    def read_output(self):
        while True:
            value = self.process.stdout.read(1)
            self.output.put(value)
            if not value:
                return

    def read_errors(self):
        for value in self.process.stderr:
            self.errors.put(value)

    def packet(self):
        header = bytearray()
        while True:
            value = self.output.get(timeout=3)
            if value == b"\0":
                break
            if not value:
                raise AssertionError("Debugger stream closed before a packet")
            header.extend(value)
        if not header.isdigit():
            raise AssertionError(f"Invalid DBGp length header: {header!r}")
        body = b"".join(self.output.get(timeout=3) for _ in range(int(header)))
        if self.output.get(timeout=3) != b"\0":
            raise AssertionError("Missing DBGp packet terminator")
        return ET.fromstring(body)

    def send(self, command):
        self.process.stdin.write(command.encode("ascii") + b"\0")
        self.process.stdin.flush()

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=3)
        for thread in self.threads:
            thread.join(timeout=3)
        for stream in (self.process.stdin, self.process.stdout, self.process.stderr):
            stream.close()


class RuntimeRegressions(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory(prefix="ahk-runtime-")
        self.addCleanup(self.folder.cleanup)
        # resolve() expands an 8.3 short name (%TEMP% is C:\Users\RUNNER~1\... on
        # GitHub runners) to the long form the engine reports in paths and stacks.
        self.root = Path(self.folder.name).resolve()

    def script(self, source, name="sample.ahk"):
        path = self.root / name
        path.write_text(source, encoding="utf-8")
        return path

    def run_script(self, source, *options, stdin=None):
        return subprocess.run([str(ENGINE), "/Headless", *options, str(self.script(source))],
                              input=stdin, capture_output=True, timeout=10,
                              creationflags=CREATE_NO_WINDOW)

    def test_print_and_console_views_use_debugger_stream_packets(self):
        result = self.run_script('Print("hello 日本語")\nListVars()\n',
                                 "/Debug=stdio", stdin=b"run -i 1\0")
        self.assertEqual(result.returncode, 0, result.stderr)
        messages = packets(result.stdout)
        output = b"".join(base64.b64decode(message.text or "") for message in messages
                          if message.tag.endswith("stream"))
        self.assertIn("hello 日本語\n".encode("utf-8"), output)
        self.assertIn(b"Global Variables", output)
        self.assertEqual(messages[-1].get("status"), "stopped")

    def start_idle_debugger(self):
        session = DebugSession(self.script('Persistent()\nFileAppend("ready`n", "**")\n'))
        self.addCleanup(session.close)
        self.assertTrue(session.packet().tag.endswith("init"))
        session.send("run -i 1")
        self.assertEqual(session.errors.get(timeout=3).strip(), b"ready")
        return session

    def test_idle_debugger_wakes_and_rearms(self):
        session = self.start_idle_debugger()
        for transaction in (2, 3):
            session.send(f"status -i {transaction}")
            reply = session.packet()
            self.assertEqual(reply.get("transaction_id"), str(transaction))
            self.assertEqual(reply.get("status"), "running")
        session.send("stop -i 4")
        self.assertEqual(session.packet().get("status"), "stopped")
        self.assertEqual(session.process.wait(timeout=3), 0)

    def test_idle_debugger_detects_closed_input(self):
        session = self.start_idle_debugger()
        session.process.stdin.close()
        self.assertIn(b"Debugger error:", session.errors.get(timeout=3))
        self.assertIsNone(session.process.poll())  # Detach leaves the persistent script running.

    def test_crash_log_truncates_long_fields_without_crossing_buffers(self):
        log = self.root / "crash.log"
        result = self.run_script('throw Error(Format("{:03000}", 0), "context-marker")\n',
                                 f"/CrashLog={log}")
        self.assertEqual(result.returncode, 10, result.stderr)
        content = log.read_text(encoding="utf-8")
        message = content.split("  Message: ", 1)[1].splitlines()[0]
        self.assertTrue(message)
        self.assertEqual(set(message), {"0"})
        self.assertLessEqual(len(message.encode("utf-8")), 2047)
        self.assertIn("  What: context-marker\n", content)

    def test_crash_log_indents_stack_lines(self):
        # The crash log wrote Error.Stack raw after "  Stack:": unindented and CRLF-terminated.
        log = self.root / "stack.log"
        result = self.run_script('Inner() {\n    throw Error("deep")\n}\nOuter() => Inner()\nOuter()\n',
                                 f"/CrashLog={log}")
        self.assertEqual(result.returncode, 10, result.stderr)
        content = log.read_bytes()
        self.assertNotIn(b"\r", content)
        after = content.decode("utf-8").split("  Stack:\n", 1)[1].splitlines()
        stack = after[:next(i for i, line in enumerate(after) if line.startswith("["))]  # Up to the next record.
        self.assertEqual(len(stack), 4, after)
        self.assertTrue(all(line.startswith("    ") for line in stack), stack)
        self.assertIn("[Inner]", stack[0])
        self.assertEqual(stack[-1], "    > Auto-execute")

    def test_crash_log_unicode_truncation_remains_valid_utf8(self):
        log = self.root / "unicode.log"
        source = 'text := ""\nLoop 1500\n    text .= "😀"\nthrow Error(text)\n'
        result = self.run_script(source, f"/CrashLog={log}")
        self.assertEqual(result.returncode, 10, result.stderr)
        message = log.read_text(encoding="utf-8").split("  Message: ", 1)[1].splitlines()[0]
        self.assertTrue(message)
        self.assertEqual(set(message), {"😀"})
        self.assertLessEqual(len(message.encode("utf-8")), 2047)

    def test_oversized_eval_is_catchable_and_does_not_end_the_script(self):
        source = ('#EnableEval\ntry Eval(Format("{:350000}", "") "1+2")\n'
                  'catch ValueError\n    Print("caught")\nPrint(Eval("40+2"))\n')
        result = self.run_script(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [b"caught", b"42"])

    def test_repl_recovers_after_oversized_expression(self):
        result = subprocess.run([str(ENGINE), "/Headless", "/Diag=json", "repl"],
                                input=('"' + 'x' * 17000 + '"\n40+2\n').encode("utf-8"),
                                capture_output=True, timeout=10, creationflags=CREATE_NO_WINDOW)
        self.assertEqual(result.returncode, 0, result.stderr)
        rows = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertFalse(rows[0]["ok"])
        self.assertEqual(rows[0]["type"], "ValueError")
        self.assertEqual(rows[1]["value"], "42")

    def test_eval_exact_limit_and_returned_closure(self):
        source = '''#EnableEval
expression := '"' Format("{:016382}", 1) '"'
Print(StrLen(Eval(expression)))
try Eval('"' Format("{:016383}", 1) '"')
catch ValueError
    Print("over-limit")
MakeAdder(n) {
    add := (x)=>n+x
    return Eval("add")
}
adder := MakeAdder(40)
Print(adder(2))
generated := Eval("(x)=>x+40")
Print(generated(2))
Print(Eval("Eval('6*7')"))
'''
        result = self.run_script(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [b"16382", b"over-limit", b"42", b"42", b"42"])

    def test_eval_functions_do_not_invent_coverage_lines(self):
        report = self.root / "coverage.lcov"
        result = self.run_script('#EnableEval\nx:=1\nf:=Eval("()=>42")\nPrint(f())\n',
                                 f"/Coverage={report}")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), b"42")
        lines = [line for line in report.read_text(encoding="utf-8").splitlines()
                 if line.startswith("DA:")]
        self.assertEqual(lines, ["DA:2,1", "DA:3,1", "DA:4,1"])

    def test_coverage_snapshot_includes_loaded_module_functions(self):
        self.script('#Module Lib\nLoaded() {\n    return 7\n}\n'
                    'Unused() {\n    return 0\n}\n#Module __Main\n', "helper.ahk")
        report = self.root / "modules.lcov"
        result = self.run_script('#Include helper.ahk\n#Import Lib {Loaded}\nPrint(Loaded())\n',
                                 f"/Coverage={report}")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), b"7")
        records = {}
        current = None
        for line in report.read_text(encoding="utf-8").splitlines():
            if line.startswith("SF:"):
                current = records.setdefault(Path(line[3:]).name, [])
            elif line.startswith("DA:"):
                current.append(line)
        self.assertEqual(records["sample.ahk"], ["DA:3,1"])
        self.assertEqual(records["helper.ahk"], ["DA:3,1", "DA:6,0"])

    MODULE_REF_PRELUDE = '#Module Mod\nglobal X := 1\n#Module __Main\n#Import Mod\n'

    def test_module_var_ref_held_at_exit_exits_zero(self):
        # ScriptModule::__Ref must AddRef the VarRef it returns: without it the
        # held reference and the module variable double-freed it in cleanup
        # (exit 0xC0000374 after "done" had been printed).
        source = self.MODULE_REF_PRELUDE + 'ref := &Mod.X\n%ref% := %ref% + 1\nPrint(Mod.X)\nPrint("done")\n'
        result = self.run_script(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [b"2", b"done"])

    def test_module_var_ref_byref_and_release_keep_the_variable(self):
        # Same defect through a ByRef parameter: the callee's write landed, then
        # the Release of the __Ref result freed the VarRef the variable aliased,
        # so the next read of Mod.X was an UnsetError and the exit code was
        # still 0xC0000374 (the error exit's cleanup double-freed it).
        source = (self.MODULE_REF_PRELUDE
                  + 'Bump(&v) {\n    v += 10\n}\n'
                  + 'Bump(&Mod.X)\nPrint(Mod.X)\n'
                  + 'ref := &Mod.X\nref := ""\nPrint(Mod.X)\n'
                  + 'Mod.X := 3\nPrint(Mod.X)\nPrint("done")\n')
        result = self.run_script(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [b"11", b"11", b"3", b"done"])

    def test_check_shared_child_preserves_results_and_never_runs_the_body(self):
        marker = self.root / "executed.txt"
        source = f'''sentinel := 42
valid := Check('#DllLoad kernel32.dll`nFileAppend("executed", "{marker}")')
invalid := Check("x := (`n")
Print(JSON.Stringify({{ok:valid.Ok, validDiagnostics:valid.Diagnostics.Length,
    invalid:invalid.Ok, severity:invalid.Diagnostics[1].Severity,
    message:invalid.Diagnostics[1].Message, line:invalid.Diagnostics[1].Line,
    hasRaw:StrLen(invalid.Raw)>0, sentinel:sentinel}}))
'''
        result = self.run_script(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        record = json.loads(result.stdout)
        self.assertEqual(record["ok"], 1)
        self.assertEqual(record["validDiagnostics"], 0)
        self.assertEqual(record["invalid"], 0)
        self.assertEqual(record["severity"], "error")
        self.assertTrue(record["message"])
        self.assertGreater(record["line"], 0)
        self.assertTrue(record["hasRaw"])
        self.assertEqual(record["sentinel"], 42)
        self.assertFalse(marker.exists())

    def test_check_rejects_nul_with_a_source_location(self):
        for expression, location in (
            ('Chr(0) "x := 1"', (1, 1)),
            ('"x := 1" Chr(0) "1 +"', (1, 7)),
            ('"x := 1" Chr(13) Chr(10) "y := 2" Chr(0)', (2, 7)),
            ('Chr(10) Chr(10) Chr(0) Chr(0)', (3, 1)),
        ):
            with self.subTest(expression=expression):
                result = self.run_script(f'''global checked := Check({expression})
Print(JSON.Stringify([checked.Ok, checked.Raw, checked.Diagnostics]))
''')
                self.assertEqual(result.returncode, 0, result.stderr)
                ok, raw, diagnostics = json.loads(result.stdout)
                self.assertEqual((ok, raw, len(diagnostics)), (0, "", 1))
                d = diagnostics[0]
                self.assertEqual((d["Type"], d["Severity"], d["Code"]), ("SyntaxError", "error", 13))
                self.assertEqual((d["Line"], d["Column"]), location)
                self.assertIn("U+0000", d["Message"])

    def test_check_decoded_fields_match_full_utf8_record(self):
        for suffix in ("é" * 2045, "é" * 2045 + "x", "é" * 2046,
                       "é" * 3000 + ' "日本語\\tail"'):
            expected = "x = " + suffix
            with self.subTest(utf8_bytes=len(expected.encode("utf-8"))):
                result = self.run_script(f'''global checked := Check('{expected}')
Print(JSON.Stringify([checked.Ok, checked.Raw, checked.Diagnostics[1]]))
''')
                self.assertEqual(result.returncode, 0, result.stderr)
                ok, raw, diagnostic = json.loads(result.stdout)
                self.assertEqual(ok, 0)
                record = json.loads(raw)
                self.assertEqual(record["extra"], expected)
                for field in ("Severity", "Type", "Code", "Message", "Extra", "File", "Line", "Column"):
                    self.assertEqual(diagnostic[field], record[field.lower()])

    def uncaught_report(self, source):
        result = self.run_script(source)
        self.assertEqual(result.returncode, 10, result.stderr)
        return result.stderr.decode("utf-8", "replace")

    def uncaught_diagnostic(self, source):
        result = self.run_script(source, "/Diag=json")
        self.assertEqual(result.returncode, 10, result.stderr)
        lines = result.stderr.decode("utf-8", "replace").splitlines()
        record = json.loads(next(line for line in lines if line.startswith("{")))
        self.assertEqual(record["kind"], "diagnostic")
        self.assertEqual(Path(record["file"]).name, "sample.ahk")
        return record

    def test_uncaught_plain_object_with_file_and_line_but_no_message_is_reported(self):
        # Script::ShowError read an uninitialized token as the file name when the thrown
        # object had own File and Line but neither Message nor Extra: the process died with
        # 0xC0000409 and printed nothing.
        source = 'x := 1\nthrow {File: "nonexistent.ahk", Line: 7}\n'
        self.assertIn("sample.ahk (2) : ==> Unhandled exception.", self.uncaught_report(source))
        record = self.uncaught_diagnostic(source)
        self.assertEqual((record["message"], record["line"]), ("Unhandled exception.", 2))
        self.assertEqual(record["source"], 'throw {File: "nonexistent.ahk", Line: 7}')
        # A File and Line that name a loaded line are reported instead of the throw site.
        source = 'x := 1\nthrow {File: A_LineFile, Line: 1}\n'
        self.assertIn("sample.ahk (1) : ==> Unhandled exception.", self.uncaught_report(source))
        self.assertEqual(self.uncaught_diagnostic(source)["line"], 1)

    def test_uncaught_error_report_names_the_error_line_not_the_throw_line(self):
        # The report passed Message or Extra to GetLine as the file name, so Error.File and
        # Error.Line were never resolved and the throw site was always shown.
        source = 'x := 1\ny := 2\ne := Error("made on 3")\nz := 3\nw := 4\nthrow e\n'
        text = self.uncaught_report(source)
        self.assertIn("sample.ahk (3) : ==> made on 3", text)
        self.assertIn("sample.ahk (6) : [] throw(e)", text)  # The call stack keeps the throw site.
        record = self.uncaught_diagnostic(source)
        self.assertEqual((record["type"], record["line"]), ("Error", 3))
        self.assertEqual(record["source"], 'e := Error("made on 3")')
        source = 'x := 1\ny := 2\nz := 3\nthrow {File: A_ScriptFullPath, Line: 2, Message: "m"}\n'
        self.assertIn("sample.ahk (2) : ==> m", self.uncaught_report(source))
        record = self.uncaught_diagnostic(source)
        self.assertEqual((record["message"], record["line"], record["source"]), ("m", 2, "y := 2"))

    def test_uncaught_error_made_inside_a_function_names_its_line(self):
        # Since upstream 1c1994e1 preparsing unlinks every function body from its module's
        # line list, so a GetLine that walked only those lists missed lines inside functions
        # and the report fell back to the throw site.
        source = 'F() {\n    x := 1\n    e := Error("made on 3")\n    y := 2\n    throw e\n}\nF()\n'
        self.assertIn("sample.ahk (3) : ==> made on 3", self.uncaught_report(source))
        record = self.uncaught_diagnostic(source)
        self.assertEqual((record["line"], record["source"]), (3, '    e := Error("made on 3")'))

    HEADLESS_DIALOGS = ('Print(MsgBox("hello", "T1"))\n'
                        'Print(MsgBox("pick", "T2", "YesNoCancel Default2"))\n'
                        'ib := InputBox("Name?", "T3", , "Bob")\n'
                        'Print(ib.Result " " ib.Value)\n'
                        'Print("[" FileSelect() "] " FileSelect("M").Length)\n'
                        'Print("[" DirSelect(, , "Pick one") "]")\n')

    def test_headless_dialogs_answer_as_enter_and_report_on_stderr(self):
        # Before 2026-11-16 /Headless covered only error dialogs: these blocked until killed.
        result = self.run_script(self.HEADLESS_DIALOGS)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [b"OK", b"No", b"OK Bob", b"[] 0", b"[]"])
        report = result.stderr.decode("utf-8").splitlines()
        self.assertEqual([line.split(" : ", 1)[1] for line in report], [
            '==> Headless MsgBox "T1" answered OK: hello',
            '==> Headless MsgBox "T2" answered No: pick',
            '==> Headless InputBox "T3" answered OK: Name?',
            '==> Headless FileSelect "Select File - sample.ahk" answered Cancel: ',
            '==> Headless FileSelect "Select File - sample.ahk" answered Cancel: ',
            '==> Headless DirSelect "sample.ahk" answered Cancel: Pick one',
        ])
        self.assertTrue(report[0].endswith("sample.ahk (1) : " + report[0].split(" : ", 1)[1]))

    def test_headless_dialogs_are_dialog_records_under_diag_json(self):
        result = self.run_script(self.HEADLESS_DIALOGS, "/Diag=json")
        self.assertEqual(result.returncode, 0, result.stderr)
        records = [json.loads(line) for line in result.stderr.decode("utf-8").splitlines()]
        self.assertEqual([(r["kind"], r["dialog"], r["title"], r["result"], r["line"]) for r in records], [
            ("dialog", "MsgBox", "T1", "OK", 1), ("dialog", "MsgBox", "T2", "No", 2),
            ("dialog", "InputBox", "T3", "OK", 3), ("dialog", "FileSelect", "Select File - sample.ahk", "Cancel", 5),
            ("dialog", "FileSelect", "Select File - sample.ahk", "Cancel", 5), ("dialog", "DirSelect", "sample.ahk", "Cancel", 6),
        ])
        self.assertEqual(records[0]["text"], "hello")
        self.assertEqual(Path(records[0]["file"]), self.root / "sample.ahk")

    def test_script_get_lines_finds_lines_inside_functions(self):
        source = ('F() {\n    x := 1\n    return _ScriptGetLines(A_LineFile, 2)\n}\n'
                  'Outer() {\n    Inner() => _ScriptGetLines(A_LineFile, 6)\n    return Inner()\n}\n'
                  'Print(F()[1].Text)\nPrint(Outer()[1].Number)\n')
        result = self.run_script(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [b"x := 1", b"6"])

    def test_uncaught_object_without_a_loaded_location_reports_the_throw_site(self):
        cases = [
            ('x := 1\nthrow {Message: "m", File: A_ScriptFullPath, Line: 999999}\n', "m", ""),
            ('x := 1\nthrow {Line: 3}\n', "Unhandled exception.", ""),
            ('x := 1\nthrow 42\n', "Unhandled exception.", "42"),
            ('x := 1\nthrow "text"\n', "Unhandled exception.", "text"),
        ]
        for source, message, extra in cases:
            with self.subTest(source=source):
                self.assertIn(f"sample.ahk (2) : ==> {message}", self.uncaught_report(source))
                record = self.uncaught_diagnostic(source)
                self.assertEqual((record["message"], record["extra"], record["line"]),
                                 (message, extra, 2))
        # A dynamic File property is never invoked, so a getter that throws cannot interfere.
        source = ('o := {Line: 2}\no.DefineProp("File", {Get: (*) => ThrowIt()})\n'
                  'ThrowIt() {\n    throw Error("getter")\n}\nthrow o\n')
        self.assertIn("sample.ahk (6) : ==> Unhandled exception.", self.uncaught_report(source))
        record = self.uncaught_diagnostic(source)
        self.assertEqual((record["message"], record["line"]), ("Unhandled exception.", 6))

    def diagnostic(self, source, *options):
        """Run under /Diag=json; return the result and its one schema-2 record."""
        result = self.run_script(source, "/Diag=json", *options)
        lines = result.stderr.decode("utf-8").splitlines()
        self.assertEqual(len(lines), 1, result.stderr[:400])
        record = json.loads(lines[0])
        self.assertEqual(list(record), DIAG_KEYS)
        return result, record

    def test_diag_json_record_keeps_a_300kb_message(self):
        result, record = self.diagnostic(f'msg := {LONG_MESSAGE_EXPR}\nthrow Error(msg, , "ctx")\n')
        self.assertEqual(result.returncode, 10, result.stderr[:400])
        self.assertEqual(len(record["message"]), len(LONG_MESSAGE))
        self.assertEqual(record["message"], LONG_MESSAGE)
        self.assertEqual(record["extra"], "ctx")
        self.assertEqual((record["type"], record["code"], record["line"]), ("Error", 10, 2))

    def test_diag_json_record_keeps_a_100kb_extra(self):
        result, record = self.diagnostic(
            f'extra := {LONG_EXTRA_EXPR}\nthrow Error("short message", , extra)\n')
        self.assertEqual(result.returncode, 10, result.stderr[:400])
        self.assertEqual(record["message"], "short message")
        self.assertEqual(len(record["extra"]), len(LONG_EXTRA))
        self.assertEqual(record["extra"], LONG_EXTRA)

    def test_diag_json_deep_stack_record_is_complete(self):
        source = ("Recurse(n) {\n"
                  "    if (n = 0)\n"
                  f'        throw Error({LONG_MESSAGE_EXPR}, , "deep extra")\n'
                  "    Recurse(n - 1)\n"
                  "}\n"
                  "Recurse(120)\n")
        result, record = self.diagnostic(source)
        self.assertEqual(result.returncode, 10, result.stderr[:400])
        self.assertEqual(record["message"], LONG_MESSAGE)
        self.assertEqual(record["extra"], "deep extra")
        self.assertEqual(record["line"], 3)
        self.assertTrue(record["source"].lstrip().startswith("throw Error("), record["source"])
        stack = record["stack"]
        self.assertTrue(stack.startswith(str(self.root / "sample.ahk") + " (3) : [Recurse] throw("), stack[:200])
        # Whole frames up to the thread marker, or up to Error.Stack's "... N more" cap.
        self.assertRegex(stack, r"(?:\(6\) : \[\] Recurse\(120\)\r\n> Auto-execute\r\n|\[Recurse\] Recurse\(n - 1\)\r\n\.\.\. \d+ more)$")

    def test_text_report_keeps_a_300kb_message(self):
        result = self.run_script(f'msg := {LONG_MESSAGE_EXPR}\nthrow Error(msg, , "ctx")\n')
        self.assertEqual(result.returncode, 10, result.stderr[:400])
        header, _, rest = result.stderr.decode("utf-8").partition("\n")
        self.assertIn("sample.ahk (2) : ==> ", header)
        message = header.partition(" : ==> ")[2]
        self.assertEqual(len(message), len(LONG_MESSAGE), header[-80:])
        self.assertEqual(message, LONG_MESSAGE)
        self.assertTrue(rest.startswith("     Specifically: ctx\n"), rest[:200])
        self.assertIn("     Call stack:\n", rest)
        self.assertTrue(rest.endswith("> Auto-execute\n"), rest[-200:])

    def test_stderr_file_mirrors_a_long_record(self):
        mirror = self.root / "stderr.txt"
        result, record = self.diagnostic(f"throw Error({LONG_MESSAGE_EXPR})\n", f"/StdErrFile={mirror}")
        self.assertEqual(record["message"], LONG_MESSAGE)
        self.assertEqual(mirror.read_bytes(), result.stderr)


if __name__ == "__main__":
    unittest.main()
