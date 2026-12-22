"""Native MCP envelope regressions; stdlib only, bounded subprocess per exchange.

Protocol: https://modelcontextprotocol.io/specification/2025-06-18/basic
Lifecycle: https://modelcontextprotocol.io/specification/2025-06-18/basic/lifecycle
Usage: python tests/test_mcp_protocol.py [AutoHotkey.exe]
"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

EXE = Path(sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-")
           else "bin/AutoHotkey64.exe").resolve()


def request(method="ping", id=1, **fields):
    return {"jsonrpc": "2.0", "id": id, "method": method, **fields}


def init_params(version="2025-06-18"):
    return {"protocolVersion": version, "capabilities": {},
            "clientInfo": {"name": "protocol-regression", "version": "1"}}


class McpProtocolTests(unittest.TestCase):
    def exchange(self, *messages):
        data = "".join((m if isinstance(m, str) else json.dumps(m)) + "\n" for m in messages)
        r = subprocess.run([str(EXE), "mcp"], input=data, capture_output=True,
                           text=True, encoding="utf-8", errors="strict", timeout=8,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stderr, "")
        return [json.loads(line) for line in r.stdout.splitlines()]

    def assert_error(self, message, code, id=None):
        rows = self.exchange(message)
        self.assertEqual(len(rows), 1, rows)
        self.assertEqual(rows[0]["jsonrpc"], "2.0")
        self.assertEqual(rows[0]["id"], id)
        self.assertEqual(rows[0].get("error", {}).get("code"), code, rows)

    def call_tool(self, name, **arguments):
        rows = self.exchange(request("tools/call", id="t", params={"name": name, "arguments": arguments}))
        self.assertEqual(len(rows), 1, rows)
        self.assertNotIn("error", rows[0], rows)
        return json.loads(rows[0]["result"]["content"][0]["text"])

    def test_engine_tools_are_listed(self):
        rows = self.exchange(request("tools/list"))
        names = [tool["name"] for tool in rows[0]["result"]["tools"]]
        for name in ("check", "run", "test"):
            self.assertIn(name, names)
        self.assertEqual(names, sorted(names))

    def test_win32_fields_reject_nul_without_dispatch_or_id_truncation(self):
        with tempfile.TemporaryDirectory(prefix="ahk-mcp-") as td:
            script = Path(td, "probe.ahk")
            marker = Path(td, "ran.txt")
            script.write_text('FileAppend("ran", A_ScriptDir "\\ran.txt")\n', encoding="utf-8")
            cases = [(name, "file", {"file": str(script) + "\0suffix", "line": 1})
                     for name in ("run", "test", "check", "source_outline", "get_source_context", "ast_outline")]
            cases += [
                ("run", "cwd", {"file": str(script), "cwd": td + "\0suffix"}),
                ("run", "args[1]", {"file": str(script), "args": ["valid", "a\0b"]}),
                ("workspace_symbols", "root", {"root": td + "\0suffix"}),
            ]
            calls = [request("tools/call", id=f"probe\0{i}", params={"name": name, "arguments": args})
                     for i, (name, _, args) in enumerate(cases)]
            rows = self.exchange(*calls, request(id="after\0error"))
            self.assertEqual(len(rows), len(cases) + 1)
            self.assertFalse(marker.exists(), "rejected input ran the prefix script")
            for row, call, (name, field, _) in zip(rows, calls, cases):
                with self.subTest(tool=name, field=field):
                    self.assertEqual(row["id"], call["id"])
                    self.assertEqual(row["error"]["code"], -32603)
                    self.assertIn(field, row["error"]["message"])
                    self.assertIn("NUL", row["error"]["message"])
            self.assertEqual(rows[-1], {"jsonrpc": "2.0", "id": "after\0error", "result": {}})

    def test_outline_distinguishes_declarations_from_literal_text(self):
        with tempfile.TemporaryDirectory(prefix="ahk-mcp-") as td:
            script = Path(td).resolve() / "outline.ahk"
            script.write_text("\n".join([
                "; F2::comment", 'Print("a::b")', "Print('a::b')", 'x := 1  ; F3::comment',
                "/*", "Ghost() => 1", "F4::ignored", "*/",
                's := "', "(LTrim", "F5::inside text", "class Ghost {", ')"',
                "class MathTest {", "  static Twice(n) => n * 2", '  Static Other(v := "::") {',
                "    return v", "  }", "}", 'F6::Print("::")', "CapsLock & x Up::return",
                "::btw::by the way", ":*:don't::do not", "'::return", "Last() => 42", "`;::return",
            ]) + "\n", encoding="utf-8")
            expected = [("class", "MathTest", 14), ("function", "Twice", 15),
                        ("function", "Other", 16), ("hotkey", "F6", 20),
                        ("hotkey", "CapsLock & x Up", 21), ("hotkey", "::btw", 22),
                        ("hotkey", ":*:don't", 23), ("hotkey", "'", 24),
                        ("function", "Last", 25), ("hotkey", "`;", 26)]
            cli = Path(__file__).resolve().parents[1] / "debugger-tool" / "mcp-ahk" / "cli.ahk"
            for name, field, path in (("source_outline", "file", str(script)),
                                      ("workspace_symbols", "root", str(script.parent))):
                with self.subTest(tool=name):
                    result = self.call_tool(name, **{field: path})
                    actual = [(s["kind"], s["name"], s["line"]) for s in result["symbols"]]
                    self.assertEqual(actual, [s for s in expected if field == "file" or s[0] != "hotkey"])
                    ref = subprocess.run([str(EXE), "/Headless", str(cli), name, path, "--raw"],
                                         capture_output=True, encoding="utf-8", timeout=8,
                                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                    self.assertEqual(ref.returncode, 0, ref.stderr)
                    self.assertEqual(json.loads(ref.stdout), result)

    def test_outline_keeps_quoted_semicolons_while_editing(self):
        with tempfile.TemporaryDirectory(prefix="ahk-mcp-") as td:
            script = Path(td, "editing.ahk")
            script.write_text('example(x := "a ; b") => x\n'
                              "static Other(x := 'a ; b') { ; comment\n}\n"
                              '; ::hidden::ignored\n; `;::return\n', encoding="utf-8")
            for name, field, path in (("source_outline", "file", str(script)),
                                      ("workspace_symbols", "root", td)):
                with self.subTest(tool=name):
                    result = self.call_tool(name, **{field: path})
                    self.assertEqual([(s["name"], s["line"]) for s in result["symbols"]],
                                     [("example", 1), ("Other", 2)])

    def test_server_status_tool_count_matches_discovery(self):
        rows = self.exchange(
            request("tools/list", id="list"),
            request("tools/call", id="status", params={"name": "server_status", "arguments": {}}),
        )
        self.assertEqual(len(rows), 2, rows)
        tools = rows[0]["result"]["tools"]
        status = json.loads(rows[1]["result"]["content"][0]["text"])
        self.assertEqual(status["toolsRegistered"], len(tools))

    def test_check_tool_reports_parse_outcome(self):
        with tempfile.TemporaryDirectory(prefix="ahk-mcp-") as td:
            good = Path(td) / "good.ahk"
            good.write_text("x := 1\n", encoding="utf-8")
            bad = Path(td) / "bad.ahk"
            bad.write_text("x := 1\ny := (\n", encoding="utf-8")
            result = self.call_tool("check", file=str(good))
            self.assertEqual((result["ok"], result["exitCode"], result["diagnostics"]), (True, 0, []))
            result = self.call_tool("check", file=str(bad))
            self.assertEqual((result["ok"], result["exitCode"]), (False, 13))
            self.assertEqual(result["diagnostics"][0]["kind"], "diagnostic")
            self.assertGreaterEqual(result["diagnostics"][0]["line"], 1)
            self.assertIn("bad.ahk", result["diagnostics"][0]["file"].lower())

    def test_run_and_test_tools_capture_streams_and_kill_at_timeout(self):
        with tempfile.TemporaryDirectory(prefix="ahk-mcp-") as td:
            script = Path(td) / "run.ahk"
            script.write_text('Print("hi {}", A_Args[1])\nFileAppend("warn`n", "**")\nthrow Error("boom")\n',
                              encoding="utf-8")
            result = self.call_tool("run", file=str(script), args=["a b"])
            self.assertEqual((result["ok"], result["exitCode"], result["timedOut"]), (False, 10, False))
            self.assertEqual(result["stdout"], "hi a b\n")
            self.assertIn("warn", result["stderr"])
            self.assertEqual(result["diagnostics"][0]["type"], "Error")
            self.assertEqual(result["diagnostics"][0]["message"], "boom")
            failing = Path(td) / "fail.ahk"
            failing.write_text("ExitApp(14)\n", encoding="utf-8")
            result = self.call_tool("test", file=str(failing))
            self.assertEqual((result["ok"], result["exitCode"], result["mode"]), (False, 14, "test"))
            hang = Path(td) / "hang.ahk"
            hang.write_text("Persistent()\nSetTimer(() => 0, 1000)\n", encoding="utf-8")
            result = self.call_tool("run", file=str(hang), timeout_ms=500)
            self.assertTrue(result["timedOut"])
            self.assertFalse(result["ok"])
            rows = self.exchange(request("tools/call", id="bad", params={"name": "run", "arguments": {"file": str(script), "timeout_ms": 0}}))
            self.assertEqual(rows[0]["error"]["code"], -32603)
            rows = self.exchange(request("tools/call", id="missing", params={"name": "check", "arguments": {}}))
            self.assertEqual(rows[0]["error"]["code"], -32603)

    def test_jsonrpc_version_is_required_and_exact(self):
        for version in (None, "1.0", 2, True):
            with self.subTest(version=version):
                message = request()
                if version is None:
                    del message["jsonrpc"]
                else:
                    message["jsonrpc"] = version
                self.assert_error(message, -32600, 1)

    def test_initial_utf8_bom_from_powershell_is_accepted_once(self):
        rows = self.exchange("\ufeff" + json.dumps(request(id=1)), request(id=2),
                             "\ufeff" + json.dumps(request(id=3)))
        self.assertEqual(rows[0], {"jsonrpc":"2.0", "id":1, "result":{}})
        self.assertEqual(rows[1], {"jsonrpc":"2.0", "id":2, "result":{}})
        self.assertEqual(rows[2]["error"]["code"], -32700)

    def test_ids_are_strings_or_integers(self):
        for id in (None, True, [], {}, 1.5):
            with self.subTest(id=id):
                self.assert_error(request(id=id), -32600)
        for id in (0, -4, "", "request-α", 123456789012345678901234567890):
            with self.subTest(id=id):
                rows = self.exchange(request(id=id))
                self.assertEqual(rows[0]["id"], id)
                self.assertEqual(rows[0]["result"], {})

    def test_known_notifications_do_not_emit_responses_or_run_tools(self):
        messages = [{"jsonrpc": "2.0", "method": method} for method in
                    ("ping", "tools/list", "initialize", "notifications/initialized", "unknown")]
        messages += [{"jsonrpc": "2.0", "method": "tools/call", "params": {"name": "server_status"}},
                     request(id="last"), request("tools/call", id="status", params={"name": "server_status"})]
        rows = self.exchange(*messages)
        self.assertEqual(len(rows), 2, rows)
        self.assertEqual(rows[0], {"jsonrpc": "2.0", "id": "last", "result": {}})
        self.assertEqual(rows[1]["id"], "status")
        status = json.loads(rows[1]["result"]["content"][0]["text"])
        self.assertEqual(status["toolCalls"]["server_status"], 1)

    def test_initialize_validates_required_fields(self):
        bad = [None, {}, {**init_params(), "protocolVersion": 9},
               {**init_params(), "protocolVersion": ""},
               {**init_params(), "capabilities": []},
               {**init_params(), "clientInfo": {}},
               {**init_params(), "clientInfo": {"name": "client", "version": 1}}]
        for params in bad:
            with self.subTest(params=params):
                self.assert_error(request("initialize", params=params), -32602, 1)

    def test_initialize_negotiates_only_supported_versions(self):
        for proposed, expected in (("2025-06-18", "2025-06-18"),
                                   ("2024-11-05", "2024-11-05"),
                                   ("2099-01-01", "2025-06-18")):
            with self.subTest(proposed=proposed):
                rows = self.exchange(request("initialize", params=init_params(proposed)))
                self.assertEqual(rows[0]["result"]["protocolVersion"], expected)
                self.assertEqual(rows[0]["result"]["capabilities"], {"tools": {}})

    def test_invalid_methods_and_params_report_protocol_errors(self):
        self.assert_error(request(method=42), -32600, 1)
        self.assert_error(request(method="missing"), -32601, 1)
        self.assert_error(request(params=[]), -32602, 1)
        self.assert_error(request("tools/call", params={"name": "server_status", "arguments": []}), -32602, 1)
        self.assert_error(request("notifications/initialized"), -32601, 1)

    def test_parse_errors_do_not_kill_session(self):
        rows = self.exchange('{"jsonrpc":', request(id="after-error"))
        self.assertEqual(rows[0]["error"]["code"], -32700)
        self.assertEqual(rows[1]["id"], "after-error")

    def test_invalid_json_numbers_and_control_characters_are_parse_errors(self):
        for raw in ('{"jsonrpc":"2.0","id":01,"method":"ping"}',
                    '{"jsonrpc":"2.0","id":1.,"method":"ping"}',
                    '{"jsonrpc":"2.0","id":1,"method":"pi\tng"}'):
            with self.subTest(raw=raw):
                self.assert_error(raw, -32700)

    def test_integral_number_ids_round_trip_without_float_conversion(self):
        for lexeme in ("1.0", "1e3", "100e-2", "1e100"):
            with self.subTest(lexeme=lexeme):
                rows = self.exchange('{"jsonrpc":"2.0","id":' + lexeme + ',"method":"ping"}')
                self.assertEqual(rows[0]["id"], json.loads(lexeme))
                self.assertEqual(rows[0]["result"], {})


if __name__ == "__main__":
    unittest.main()
