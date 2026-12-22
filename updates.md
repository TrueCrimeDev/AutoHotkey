# Updates — Fork Changes Reference

This document covers everything added on top of upstream AutoHotkey `v2.1-alpha.41` in this fork. Use it as the entry point for "what's new and how do I use it."

## Overview at a glance

| Feature | Surface | Off-by-default? |
|---|---|---|
| Runtime expression evaluator | `Eval(expr)` BIF | Yes — gated |
| Eval gate (CLI form) | `/Eval` flag | n/a |
| Eval gate (script form) | `#EnableEval` directive | n/a |
| Println-style stdout helper | `Print(text)` BIF | Always on |
| Console mirror of main-window views | `KeyHistory()`/`ListLines()`/`ListVars()`/`ListHotkeys()` print to stdout when attached | Always on |
| Parse-failure error class | `SyntaxError` (extends `Error`) | Always on |
| Crash logging | `/CrashLog=path` flag | Yes — gated |
| Crash logging (script form) | `#CrashLog path` directive | Yes — gated |
| Stderr file tee | `/StdErrFile=path` flag | Yes — gated |
| Line coverage (LCOV) | `/Coverage=path` flag (see §17) | Yes — gated |
| Live-object inspector | `Inspect(Value, Depth?, MaxItems?)` BIF; REPL object results (see §18) | Always on |
| Native child-process pipes | `ProcessPipe(Command, Args?, WorkingDir?)` class (see §19) | Always on |
| Agent-oriented trace | `/Trace=json` (see §20) | Yes — gated |
| Engine tools in the native MCP server | `check`, `run`, `test` tools of the `mcp` verb (see §21) | n/a |
| External-signal exit code | `code=130` for Ctrl+C / close | Always on (gate is whether crash log is on) |
| Interactive / pipe-driven REPL | `repl` subcommand (see §16) | n/a — explicit mode |
| Debugger connection notices | `Debugger error: ...` line or JSON warning instead of a modal prompt (see §22) | Always on |

Everything else inherited from upstream `v2.1-alpha.41` works as documented upstream (implicit `export` for names defined inside a `#Module`, tail-call unset propagation, maybe-operator short-circuit, default-unset returns in v2.1 mode, etc.). The per-release notes are in `docs/alpha/`; `v2.1-alpha.38.md` covers the latest merge (2026-11-12: open structures, `Struct.At(buffer)` and addresses below 65536, `ObjGetDataPtr` returning unset, three module fixes); `v2.1-alpha.37.md` covers `unset` as a null DllCall pointer, `Struct.__New(fieldValues*)`, `IsSet(a.b)` and `Struct.At(ptr)`; `v2.1-alpha.36.md` includes the fork's fix to `ObjCreateWithDataPtr` on native classes. `examples/Alpha31_Example.ahk` remains the runnable showcase of the alpha.31 changes.

---

## 1. `Eval(expr)` — runtime expression evaluator

Evaluates an AHK expression string against the caller's live scope. Reads and writes caller locals, calls methods, runs v2.1 expression features (maybe operator, unset propagation) — anything you could type as the right-hand side of `x := ...` works inside `Eval(...)`.

### Quick example

```ahk
#Requires AutoHotkey v2.1-alpha.29
#EnableEval

x := 10
y := 20

Print(Eval("x + y"))                              ; -> 30
Eval("x := x + 1")                                ; mutates caller's x
Print(x)                                          ; -> 11
Print(Eval("((a, b) => a * a + b * b)(2, 3)"))    ; -> 13
```

(`Array` has no `Map` or `Reduce` method, so an expression such as
`[1,2,3].Map(...)` throws `MethodError`.)

### Signature

```
result := Eval(Expression)
```

- `Expression` (String) — any AHK expression. Assignments (`:=`, `+=`, etc.) are valid expressions.
- Returns the evaluated value. May be `unset` if the expression is unset-valued (e.g., `Eval("[1,,3].RemoveAt(2)")` in v2.1 mode).

### Errors

| When | Class | Notes |
|---|---|---|
| Gate not enabled | `Error` | Message: `"Eval is disabled (add #EnableEval to your script or pass /Eval)"` |
| Input doesn't parse | `SyntaxError` | `.Message` carries the parser's diagnostic, `.What` is `"Eval"`, `.Extra` is the offending token or fragment the parser reported (`""` when it reported none), `.Stack` is the script call stack at the `Eval` call; `.File = "_Eval"`, `.Line = 0`, `.Column = 0` (column info is best-effort and currently always 0). Before 2026-10-09 the object had no `What`, `Extra` or `Stack` (§23). |
| Input longer than 16,384 UTF-16 code units | `ValueError` | `"Eval expression exceeds the 16384-character limit."`, raised before parsing |
| Identifier missing in caller scope | `UnsetError` | Same as inline code |
| Anything raised by the evaluated expression | unchanged | Propagated as-is |

### Enabling it

Either route works; they're equivalent. Pick whichever fits your workflow.

**CLI flag (for ad-hoc runs, third-party launchers, MCP/DBGp scenarios):**

```bat
bin\AutoHotkey64Console.exe /Eval script.ahk
```

From Git Bash, which rewrites an argument starting with `/` into a path, write `--eval`.

**Directive (self-documenting; recommended):**

```ahk
#Requires AutoHotkey v2.1-alpha.29
#EnableEval
; ... your script
Eval("anything")
```

Both flip the same internal flag. If both are set, no conflict.

### What it sees

`Eval(...)` resolves identifiers in this order:

1. The caller function's locals and parameters.
2. The caller function's static variables, and the outer variables a closure
   captures. A closure captures only the outer variables its own code names, so
   `inner() => Eval("c")` cannot see the outer `c` and throws
   `"This dynamic variable is not included in this closure."`.
3. Globals (including built-ins like `A_AhkVersion`).
4. Throws `UnsetError` if the name is genuinely missing.

Assigning to a name the caller's scope does not have creates a variable there,
so a typo in an assignment is not caught:

- At global scope (the auto-execute section), `Eval("n := 7")` creates the
  global `n`, which a function can then read through a `global n` declaration.
- Inside a function, it adds a new local to that function. A later `Eval` in the
  same call reads the value; no global is created or changed. The value is gone
  when the call returns, so the next call starts with the name unassigned and
  reading it before assigning throws `UnsetError`.
- If that name is also a global, the new local hides it from then on: later
  calls of the same function no longer read the global through `Eval`, and
  reading the name there before assigning it throws `UnsetError`. Other
  functions still see the global. Declare `global name` in the function to make
  `Eval` read and write the global instead.

### Runtime parser repairs (September 2026)

Runtime parsing now checks balanced delimiters before creating functions, restores
existing variable lookup order after failed parses, and resolves references in new
fat-arrow bodies before execution. `Eval("(() => unsetLocal? || 42)()")` now returns
unset, matching the inline expression. This formerly crashing case is tested in
`tests/test_eval.ahk` Section F and `tests/test_console_repl.py`.

### Test coverage

`tests/test_eval.ahk` exercises:
- A: presence (`IsSet(Eval)`, `Eval is Func`)
- B: `SyntaxError` class exists and extends `Error`
- C: arithmetic, string concat, method calls, fat-arrow IIFE
- D: reads caller locals + globals
- E: writes caller locals (`Eval("x := 99")` mutates `x`)
- F: alpha.29 features pass through (maybe operator, unset propagation)
- G: `SyntaxError` with non-empty `Message` and a `Column` property on parse failure
- H: reentrancy (nested `Eval`)
- I: the `SyntaxError` carries `What` (`"Eval"`), `Extra` and `Stack` as Strings while `Message`, `File`, `Line` and `Column` are unchanged; a generic `catch Error as e` reads them; `Check("1 +")` records are unchanged

Run it with `bin\AutoHotkey64Console.exe test tests\test_eval.ahk` (the `#EnableEval` directive at the top of the file enables the BIF; no CLI flag needed). It prints `all checks passed` and exits 0.

`tests/test_eval_gated.ahk` confirms the gate is closed by default — calling `Eval(...)` without enabling it throws `"Eval is disabled"`.

---

## 2. `Print(fmt, args*)` — stdout println built-in (variadic, Format-aware)

A no-frills BIF that writes text plus a newline to stdout, UTF-8 encoded. Replaces the common boilerplate of opening `FileOpen("*", "w", "UTF-8")` and calling `.Write(text "`n")`. Since 2026-05-22, `Print` is also variadic and accepts Format-style placeholders directly, so the common `Print(Format("...", x))` idiom collapses to `Print("...", x)`.

### Signature

```
Print()                  ; blank line
Print(Text)              ; write Text as-is (no Format pass)
Print(Fmt, Values*)      ; Format(Fmt, Values*) then write
```

- Zero args: writes a blank line (just `\n`).
- One arg: writes the value plus `\n` as-is — **never goes through `Format`**. Literal `{` and `}` in the string survive (e.g. JSON snippets).
- Two or more args: the first arg is the format string; remaining args are the placeholder values. Internally delegates to the existing `Format` BIF, so all `Format` placeholder syntax works (`{}`, `{1}`, `{:08X}`, `{1:08X}`, `{{`, `}}`, etc.). Returns nothing.

### Examples

```ahk
Print("hello")                        ; hello
Print()                               ; (blank line)

x := 42
y := "world"
Print("x={}, y={}", x, y)             ; x=42, y=world
Print("first {1}, again {1}", "AA")   ; first AA, again AA
Print("0x{:08X}", 0xDEAD)             ; 0x0000DEAD

; Literal braces survive in the single-arg form:
Print("{ok: true}")                   ; {ok: true}

; The old wrapper still works (Print just consumes the formatted string):
Print(Format("x={}", 42))             ; x=42
```

If the process has no console attached (GUI app run from Explorer), the call silently does nothing — no crash, no error.

### Why it exists

The old idiom:

```ahk
stdout := FileOpen("*", "w", "UTF-8")
PrintLine(text := "") => stdout.Write(text "`n")
PrintLine("hello")
```

is now:

```ahk
Print("hello")
```

The variadic `Format` dispatch removes the next layer of friction — instead of:

```ahk
Print(Format("processing {} of {} files...", n, total))
```

you write:

```ahk
Print("processing {} of {} files...", n, total)
```

`Print` is always available (no gate, no directive). It does not exist upstream; it's a fork-only addition.

### Console mirror of main-window views

When stdout is attached (console build run from a terminal, or output redirected), the four
main-window view functions write their text to stdout instead of opening the GUI main window:

```ahk
KeyHistory()    ; key history + hook/timer status -> stdout
ListLines()     ; recently executed script lines  -> stdout
ListVars()      ; global/local variables          -> stdout
ListHotkeys()   ; hotkey table                    -> stdout
```

Tab-delimited tables (KeyHistory, ListHotkeys) are expanded to spaces at 8-column stops
so they stay aligned in any viewer (terminals, VS Code's Output panel, log files).
Otherwise the output is the same text the GUI edit control would show. With no console
attached (script launched by double-click), the GUI window opens exactly as upstream.
GUI-originated paths — tray menu, the main window's View menu, Refresh — always use the
window, never the console. Shares `Print`'s UTF-8 stdout writer.

---

## 3. `SyntaxError` — new exception class

A new error type that extends `Error`, registered alongside `ValueError`, `TypeError`, etc. Thrown by `Eval(...)` when the input string fails to parse. Available to scripts that want to throw their own parse-related errors.

### Class hierarchy

```
Error
├── MemoryError
├── OSError
├── SyntaxError      ← new
├── TargetError
├── TimeoutError
├── TypeError
├── UnsetError
│   ├── MemberError
│   │   ├── PropertyError
│   │   └── MethodError
│   └── UnsetItemError
├── ValueError
│   └── IndexError
└── ZeroDivisionError
```

### Properties

On instances thrown by `Eval`:

| Property | Type | Value |
|---|---|---|
| `Message` | String | The parser's diagnostic text |
| `What` | String | `"Eval"` (the throwing built-in function, as for any runtime error) |
| `Extra` | String | The offending token or source fragment the parser reported, e.g. `"+"` for `Eval("1 + + +")`; `""` when it reported none |
| `File` | String | `"_Eval"` |
| `Line` | Integer | `0` |
| `Column` | Integer | `0` (best-effort placeholder for v1) |
| `Stack` | String | The script call stack at the `Eval` call, in the usual `Error.Stack` format |

The object is built through the engine's own runtime-error constructor
(`Line::CreateRuntimeException` with the `SyntaxError` prototype), so `What`,
`Extra` and `Stack` are filled exactly as they are for a `TypeError` or
`ValueError` thrown by a built-in function; only `File`, `Line` and `Column`
are then set to the values above. A generic `catch Error as e` handler can
read all of them without guarding. Before 2026-10-09 the object had only the
first four, so `e.What` threw a `PropertyError` (§23).

Scripts can also throw their own:

```ahk
throw SyntaxError("custom parse failure", "MyParser", 42)
```

A `SyntaxError` the script constructs takes the usual `Error` arguments
(`Message`, `What`, `Extra`) and has the usual `Error` properties (`What`,
`Extra`, `File`, `Line`, `Stack`), but no `Column`.

---

## 4. `/CrashLog=` and `#CrashLog` — structured crash logging

Records every notable event in a script's life — startup, errors, parse failures, fatal interpreter crashes, signal-triggered exits — to an append-only text file. Independent of how the script is launched: works even when the launcher discards stderr (VSCode AHK extension, task scheduler, custom runners).

### Enabling it

Either route. Both routes are equivalent and idempotent.

**CLI flag:**

```bat
bin\AutoHotkey64Console.exe /CrashLog=C:\logs\ahk.log script.ahk
```

From Git Bash write `--crashlog='C:\logs\ahk.log'` (quoted, so bash keeps the backslashes).

**Directive (in the script):**

```ahk
#Requires AutoHotkey v2.1-alpha.29
#CrashLog C:\logs\ahk.log
```

If the directive is supplied, it wins (it runs at script-load time, after CLI parsing).

The parent directory must exist; the file itself is created (or appended to) on first write.

### File format

Append-only, UTF-8, plain text. Each event has a `[YYYY-MM-DD HH:MM:SS] [TAG] key=value …` header line. Multi-line events indent their field lines (`Message:`, `File:`, …) two spaces. The `Stack:` value is the error's own `Stack` text written as-is: its lines are not indented and end in CRLF, while the rest of the log uses LF. Treat everything up to the next `[YYYY-MM-DD` header line as part of the record.

### Event types

| Tag | When |
|---|---|
| `[START]` | First write after process launch. Fields: `pid`, `ahk=<version>`, `script=<absolute path>`, `cmdline=<full command line>`. |
| `[PARSE]` | Parse / load-time error, before auto-exec. Fields: `pid`, `file`, `line` plus indented `Message:` line. |
| `[ERROR]` | Uncaught script-level exception after all OnError handlers returned 0 / no handler registered. Fields: `pid`, `type=<ErrorClass>`, `mode=<Return\|Exit\|ExitApp>` (the mode an OnError callback receives: `Return` for a continuable runtime error such as a `MethodError`, `Exit` for a `throw`) plus indented `Message:` / `File:` / `Line:` / `What:` / `Extra:` / `Stack:` lines. |
| `[FATAL]` | Interpreter-level SEH fault caught by `SetUnhandledExceptionFilter`. Fields: `pid`, `code=0x<hex>`, `address=0x<hex>` plus indented `LastFile:` / `LastLine:` / `LastHotkey:` lines (currently empty placeholders — see "Known limitations"). |
| `[EXIT]` | Process termination — written by every exit path. Fields: `pid`, `code`, `reason=<name>`. |

### Reason names in `[EXIT]`

| Reason | Exit code | When |
|---|---|---|
| `Normal` | 0 | Clean exit (`ExitApp`, `ExitApp 0`, fall-through) |
| `ExitApp(n)` | n | Intentional non-zero exit via `ExitApp(n)` for n ∉ {0,10,11,12,13,14,64} |
| `Error` | 10 | Uncaught script exception |
| `Critical` | 11 | Internal/critical error |
| `Fatal` | 11 | SEH unhandled exception |
| `Parse` | 12 | Parse / load failure |
| `Check` | 13 | `check` subcommand verdict |
| `Test` | 14 | `test` subcommand verdict |
| `Usage` | 64 | CLI usage error |
| `ExternalSignal` | 130 | Ctrl+C / Ctrl+Break / console close / logoff / shutdown |

`Fatal` and `Critical` share code 11; the reason names disambiguate.

### Example log

```
[2026-05-13 21:35:14] [START] pid=12345 ahk=2.1-alpha.41+Console script=C:\Users\me\app.ahk cmdline="bin\AutoHotkey64Console.exe /CrashLog=C:\logs\ahk.log app.ahk"
[2026-05-13 21:43:22] [ERROR] pid=12345 type=MethodError mode=Return
  Message: This value of type "String" has no method named "DoStuff".
  File: C:\Users\me\Lib\Clip.ahk
  Line: 142
  What:
  Extra:
  Stack:
C:\Users\me\Lib\Clip.ahk (142) : [Clip.Foo] s.DoStuff()
C:\Users\me\app.ahk (33) : [Clip.StartMonitor] Clip.Foo()
> Auto-execute
[2026-05-13 21:43:22] [EXIT] pid=12345 code=10 reason=Error
```

### How records persist through crashes

Every record is written as **open-write-flush-close** — the file handle is never held open between events. A `FlushFileBuffers` follows every write. This means: even if the next event is a fatal interpreter crash that corrupts buffered state, the previous records are already safely on disk.

### Threading

All log writes go through one process-global `CRITICAL_SECTION`. Hook threads, the main thread, and the SEH/console-signal callbacks all serialize through the same lock.

### OnError integration

`[ERROR]` records are written **only when the exception escapes all OnError handlers**. If any OnError handler returns `1` (consume), no `[ERROR]` is written.

```ahk
#CrashLog C:\logs\ahk.log
OnError((e, mode) => 1)   ; consume → no [ERROR] record
throw Error("silenced")
```

```ahk
#CrashLog C:\logs\ahk.log
OnError((e, mode) => 0)   ; let propagate → [ERROR] written
throw Error("logged")
```

This is intentional: scripts that have their own error-handling discipline shouldn't double-log.

### Known v1 limitations

- `[FATAL]`'s `LastFile` / `LastLine` / `LastHotkey` fields are placeholder empty strings. Pulling them safely from globals inside an SEH filter requires more plumbing than v1 included. The exception code and address are accurate.
- The SEH filter can be deadlocked if the main thread crashes while holding the crash-log lock. Extremely rare in practice; documented in the source for a future hardening.
- Other Windows components (Visual C++ runtime, WER, debuggers) can install their own unhandled-exception filter that supersedes ours. If that happens, our `[FATAL]` won't fire. No workaround from user space.
- `/CrashLog=` paths are resolved relative to the working directory. Use absolute paths for predictable behaviour across launchers.

---

## 5. `/StdErrFile=` — duplicate stderr to a file

When the script writes anything to stderr (via the existing `/ErrorStdOut` path), the same bytes are also appended to the file at the supplied path. Composes with `/ErrorStdOut[=encoding]`.

### Usage

```bat
bin\AutoHotkey64Console.exe /ErrorStdOut /StdErrFile=C:\logs\ahk.stderr script.ahk
```

From Git Bash write `//ErrorStdOut --stderrfile='C:\logs\ahk.stderr'`.

The file gets the same byte-for-byte content the terminal's stderr would have received. If `/ErrorStdOut` is not set, this fork's headless paths still emit stderr, so the file still gets the formatted error output.

There is **no** `#StdErrFile` directive in v1 — stderr redirection is fundamentally a launcher concern; if the script could opt itself in, log-and-relaunch would be required to capture stderr from before the directive was parsed.

---

## 6. Console signal handling — exit code 130

`SetConsoleCtrlHandler` is installed at startup. On `CTRL_C_EVENT`, `CTRL_BREAK_EVENT`, `CTRL_CLOSE_EVENT`, `CTRL_LOGOFF_EVENT`, `CTRL_SHUTDOWN_EVENT`, the handler:

1. Writes `[EXIT] code=130 reason=ExternalSignal` to the crash log (if enabled).
2. Returns `FALSE` so the OS proceeds with its default action (process termination).

This means Ctrl+C in a launching terminal correctly distinguishes "user killed it" from "script exited normally" in the log.

Interaction with `OnExit` script callbacks: the console handler runs on a separate OS thread. The script's main thread may or may not get a chance to run `OnExit` depending on the signal type (CTRL_C is more lenient; CLOSE/LOGOFF/SHUTDOWN terminate aggressively). The crash log entry is written from the handler thread, so it's guaranteed regardless.

---

## 7. Exit code reference (combined)

Existing exit-code taxonomy is preserved unchanged from the fork's prior behaviour. The added codes are `130` for external signals and `124` for `/Timeout`.

| Code | Meaning | Crash log `reason=` |
|---|---|---|
| `0` | Success | `Normal` |
| `1`–`9`, `15`–`63`, `65`–`123`, `125`–`129`, `131`–`255` | `ExitApp(n)` with non-reserved n | `ExitApp(n)` |
| `10` | Uncaught script-level exception | `Error` |
| `11` | Internal/critical error OR SEH fault | `Critical` or `Fatal` |
| `12` | Parse / load failure | `Parse` |
| `13` | `check` subcommand failed | `Check` |
| `14` | `test` subcommand failed | `Test` |
| `64` | CLI usage error | `Usage` |
| `124` | Stopped by `/Timeout` | `Timeout` |
| `130` | Ctrl+C / Ctrl+Break / console close / logoff / shutdown | `ExternalSignal` |

Under `test`, a script that runs to its end exits `0` and prints `TEST PASS`.
When `Exit(n)` ends a non-persistent script, the verdict follows the returned
code `n`. Only zero passes. `ExitApp(n)` passes the code through without a verdict.
An uncaught error exits `10`, a parse error exits `12`, and a persistent script
or execution failure exits `14`. Using `/validate` or `/iLib` with `run`, `test`,
`repl`, or `mcp` returns usage error `64` before dispatch.

---

## 8. CLI flag reference (fork-added flags)

All flags in this list are fork-only additions. Existing AHK flags (`/ErrorStdOut`, `/Headless`, `/Check`, `/Test`, `/Debug`, etc.) still work as documented. `--help` lists every spelling the parser accepts with its value syntax: the slash forms, the `--` aliases below, `/Debug[=host[:port]|stdio]`, `/validate`, `/iLib file`, `/restart`, `/script`, `/CPnnn` and the information switches (`--help` and its aliases, `--version`/`/version`, `--capabilities`). `tests/test_console_cli.py` checks that text against the parser's own option literals, so an option added to `ParseCmdLineArgs` without help text fails the gate.

| Flag | Effect |
|---|---|
| `/Eval` (or `--eval`) | Enable the `Eval(...)` BIF for the process. Off by default. |
| `/CrashLog=<path>` (or `--crashlog=<path>`) | Enable structured crash logging to `<path>`. Off by default. |
| `/StdErrFile=<path>` (or `--stderrfile=<path>`) | Duplicate all stderr writes to `<path>`. Off by default. |
| `/Coverage=<path>` (or `--coverage=<path>`) | Write an LCOV line-coverage report for every loaded script file to `<path>` at exit (§17). Off by default. |
| `/Strict` (or `--strict`) | With `check`: exit `13` if anything was warned about (§30). |
| `/Timeout=<seconds>` (or `--timeout=<seconds>`) | With `run` or `test`: stop the script after this long and exit `124` (§30). |
| `-e <code>` | Run code instead of a script file; repeat it to add lines (§30). |
| `/Trace=json` (or `--trace=json`) | Like `/Trace`, but one JSON event per executed statement (§20). `/Trace=text` is the default text form. |
| `--headless`, `--diag[=text\|json]`, `--check`, `--test` | Git Bash spellings of `/Headless`, `/Diag`, `/Check` and `/Test` (Git Bash turns a leading `/` into a path). `/Debug`, `/ErrorStdOut` and `/include` have no `--` form: double the slash there (`//Debug`). |

---

## 9. Script directive reference (fork-added directives)

| Directive | Effect |
|---|---|
| `#EnableEval` | Enable the `Eval(...)` BIF for this script. Same effect as the `/Eval` flag. |
| `#CrashLog <path>` | Enable structured crash logging to `<path>` for this script. Same effect as `/CrashLog=<path>`. Quoted paths are accepted. |

Both directives must appear at top-of-script scope, alongside `#Requires`, `#SingleInstance`, etc.

---

## 10. Built-in function reference (fork-added BIFs)

| Function | Signature | Effect |
|---|---|---|
| `Eval` | `Eval(Expression)` | Evaluate an AHK expression string in the caller's scope. Gated. |
| `Print` | `Print()` / `Print(Text)` / `Print(Fmt, Values*)` | Write text plus a newline to stdout, UTF-8. 2+ args dispatch through `Format(Fmt, Values*)`; 1 arg is written as-is so literal `{` / `}` survive. Always on. |
| `_ScriptGetLines` | `_ScriptGetLines(File, Line, Range?)` | (Pre-existing fork addition.) Read source-text lines around a given position. |
| `Inspect` | `Inspect(Value, Depth := 2, MaxItems := 100)` | JSON description of a live value: own values, getter/setter/method names, items, entries. Never invokes script. §18. |
| `ProcessPipe` | `ProcessPipe(Command, Args?, WorkingDir?)` | Child process with UTF-8 stdio pipes in a job object. §19. |

---

## 11. Tests in this repo

The aggregate gate runs the automated suites against one engine: the `qa/`
runner, `tests/test_eval*.ahk`, the Python checks, and `tests/run.ahk`.

Both script frameworks write JUnit XML on request, resolving a relative path
against `A_InitialWorkingDir` (the engine makes the script's directory current
first): `AHK_TEST_JUNIT=<path>` for
a `tests/Test.ahk` suite (one `testsuite`, one `testcase` per case) and
`AHK_QA_JUNIT=<path>` for `qa/run.ahk` (a `testsuites` root with one
`testsuite` per test file and one `testcase` per assertion, written to a temp
file and moved into place; a write failure is printed and leaves the exit code
alone). `qa/README.md` gives the qa shape, and CI uploads both reports.

```bat
python tests\run_console_gate.py bin\AutoHotkey64Console.exe
```

Run one `.ahk` suite with the `test` verb, for example
`bin\AutoHotkey64Console.exe test tests\test_eval.ahk`. It exits 0 on pass; §7
lists the failure codes. The Python checks take the engine path as their
argument (`python tests\test_console_coverage.py bin\AutoHotkey64Console.exe`).

The `test_crashlog_*.ahk` files are fixtures, not self-checking suites. Run one
with `/CrashLog=` and check the log with `crashlog_check.ahk`, which exits 0
when every substring is present, 14 when one is missing, and 64 on a usage
error:

```bat
bin\AutoHotkey64Console.exe /Headless /CrashLog=C:\temp\se.log tests\test_crashlog_start_exit.ahk
bin\AutoHotkey64Console.exe /Headless tests\crashlog_check.ahk C:\temp\se.log "[START]" "reason=Normal"
```

| Test | Covers |
|---|---|
| `tests/test_eval.ahk` | `Eval` BIF: A–I sections (presence, SyntaxError class, basic expressions, scope read/write, alpha.29 passthrough, SyntaxError column, reentrancy, SyntaxError `What`/`Extra`/`Stack` with unchanged `Check()` records). Uses `#EnableEval`. |
| `tests/test_eval_gated.ahk` | `Eval` BIF disabled-message when no gate is set. |
| `tests/test_crashlog_start_exit.ahk` | Clean run produces `[START]` + `[EXIT] reason=Normal`. |
| `tests/test_crashlog_error.ahk` | Uncaught throw produces `[ERROR]` + `[EXIT] reason=Error`. |
| `tests/test_crashlog_onerror_consumes.ahk` | OnError returning 1 silences `[ERROR]`. |
| `tests/test_crashlog_parse.ahk` | Deliberate syntax error → `[PARSE]` + `[EXIT] reason=Parse`. |
| `tests/test_crashlog_stderrfile.ahk` | `/StdErrFile` mirrors stderr to disk. |
| `tests/test_crashlog_directive.ahk` | `#CrashLog` directive works without CLI flag. |
| `tests/test_crashlog_exitapp_n.ahk` | `ExitApp 7` → `[EXIT] code=7 reason=ExitApp(7)`. |
| `tests/crashlog_check.ahk` | Verifier harness: asserts a log file contains given substrings. |
| `tests/run.ahk` | Single-process suite: `#Include`s every `tests/*.test.ahk` (framework in `tests/Test.ahk`), prints results, exits 14 on failure. Run with `test`; add `/Coverage=` for LCOV. |
| `tests/test_qa_runner.py` | `qa/run.ahk` contracts on a copied runner: empty discovery, summary/exit agreement, the headless flag, timeout and descendant cleanup, and the `AHK_QA_JUNIT` report (suite and case counts equal the summary, failures carry the assertion message and `file:line`, no temp file remains, an unwritable path leaves the exit code alone). |
| `qa/tests/test_inspect.ahk` | `Inspect`: primitives, depth/MaxItems clamps, arrays/maps/JSON.Object, class getters and methods, native Gui controls, cycles, 60-deep chains, 500-property objects. |
| `qa/tests/test_processpipe.ahk` | `ProcessPipe`: UTF-8 round trip, timeouts, Kill, stderr separation, 2 MB producer without deadlock, 200 KB line across chunk boundaries, argument quoting, kill-on-release, error paths. |
| `tests/test_console_coverage.py` | `/Coverage=`: DA/LF/LH consistency, structural lines excluded, per-iteration `while` counts, relative path resolution, report survives uncaught errors and `ExitApp(14)`. |
| `qa/tests/test_coverage_missing_dir.ahk` | `/Coverage=` creates a missing directory (absolute, relative, forward slashes) and reports an unwritable path on stderr, as text and under `/Diag=json` (§17). |
| `qa/tests/test_json_class.ahk` | `JSON()` and the generic constructor paths are refused; `JSON.True`/`False`/`Null` are read-only (§22). |
| `qa/tests/test_check_severity.ahk` | `Check()` reports the error record when warnings come first (§22). |
| `tests/test_debugger_fatal.py` | Refused and dropped `/Debug` connections print the stderr notice and the script continues (§22). Exits 77 without starting an engine that lacks the notice text; the gate counts that as a skip, or as a failure under `CI=true`. |
| `tests/test_debugger_property_data.py` | DBGp `property_get` over `/Debug=stdio`: 90000-, 100000- and 180000-byte ASCII values and a 20000-character emoji/CJK value arrive intact with `size` equal to the UTF-8 byte count, and `-m` limits never split a surrogate pair (§23). |
| `tests/test_runtime_regressions.py` | Console runtime boundaries: debugger stream packets, an idle `/Debug=stdio` session, crash-log field truncation, oversized `Eval`, coverage of module functions, `Check()` child isolation, and long diagnostics (§23): a 300 KB message and a 100 KB Extra reach `/Diag=json` and the text report whole, a deep-stack record is complete, and `/StdErrFile` mirrors it. |
| `tests/test_repl.sh` | `repl` subcommand end-to-end (bash under WSL; pipes stdin): values, cross-line state, error resilience, JSON mode, `ExitApp` passthrough, script-hosted session. Pass the engine as its argument. It writes `/Diag=json` and calls `wslpath`, so under Git Bash its JSON-mode and script-hosted checks fail for path reasons; the gate covers the REPL with `tests/test_console_repl.py`. |
| `tests/manual_*.ahk` | Manual verification scripts (SEH, recursion, long-running for Ctrl+C). Not run automatically. |

The alpha feature showcases under `examples/` (`examples/Alpha22_Example.ahk` through `examples/Alpha31_Example.ahk`) exercise upstream alpha features and are unaffected by the fork-only additions.

---

## 12. Build paths

CMake is the supported build route. [`BUILD.md`](BUILD.md) documents it for
MSVC x64, MSVC Win32 and mingw-w64 GCC x64, and `.github/workflows/build.yml`
builds all three configurations that way, into isolated output directories
(`out/msvc/x64`, `out/msvc/Win32`, `out/mingw/x64`). Each CI build job
syntax-checks every `.ahk` and runs `tests/run_console_gate.py` against its
fresh Console executable; the x64 jobs also run the MCP conformance check. A
build produces the console engine (`AutoHotkey64Console.exe`, or
`AutoHotkey32Console.exe` for Win32) and the GUI engine (`AutoHotkey64.exe` /
`AutoHotkey32.exe`).

### MSVC

From an x64 developer command prompt:

```cmd
cmake -S . -B build_msvc_x64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DAHK_OUTPUT_DIR=out/msvc/x64
cmake --build build_msvc_x64 --target AutoHotkey64Console AutoHotkey64 --parallel 6
python tests/run_console_gate.py out/msvc/x64/AutoHotkey64Console.exe
```

Add `-DAHK_LTO=ON` to the configure command for the whole-program optimization
that CI uses for published engines. It is off by default because it adds
several seconds to every link.

Win32 uses an x86 developer prompt, its own build and output directories, and
the targets `AutoHotkey32Console` and `AutoHotkey32`. `/Zc:preprocessor`
(required by `__VA_OPT__` in `script_func_impl.h`) is set in both
`CMakeLists.txt` and `Config.vcxproj`.

### GCC / mingw-w64

In the MSYS2 MINGW64 shell:

```bash
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja
cmake -S . -B build_mingw_x64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DAHK_OUTPUT_DIR=out/mingw/x64
cmake --build build_mingw_x64 --target AutoHotkey64Console AutoHotkey64 --parallel 6
```

`build.bat` is a convenience wrapper for this route. It builds in `build_gcc/`
with CMake's default `AHK_OUTPUT_DIR` (`bin`), so it overwrites
`bin\AutoHotkey64Console.exe` and `bin\AutoHotkey64.exe`. Set `MSYS2_ROOT` if
MSYS2 isn't at `C:\msys64`, and append `clean` to force a fresh configure.

GCC executables link their runtime statically. Some MSVC-only constructs are
guarded with `#ifdef _MSC_VER`:

- `__try`/`__except` SEH around the crash-log filter's defensive guard (mingw GCC doesn't support that syntax — bare filter still works, just without the inner reentrancy catch). Do not assume identical native exception behavior across compilers.
- Various goto-init-crossing block wraps and `std::nullptr_t` qualifications throughout `source/` (mingw GCC is stricter than MSVC).
- ASM stubs (`source/libx64call/x64call.asm` / `x64stub.asm`) have GAS-syntax twins (`x64call.s` / `x64stub.s`) for the mingw build.

### Other routes and releases

`AutoHotkeyx.sln`, `build_local.bat` and `build_vs18.cmd` remain available for
the GUI executable only. Use CMake for the Console target and for isolated
builds that do not replace the engine in `bin\`.

A `v*` tag publishes a non-draft release only after the compiler gates, the
coverage tests and the Node debugger-client builds pass. Its assets are the
MSVC x64 and Win32 GUI and Console executables, the mingw x64 executables with
`-mingw` filenames, their SHA-256 and `.capabilities.json` files, and the x64
`tree-sitter-ahk.dll`.

---

## 13. Quick recipes

### Headless script with crash logging and stderr capture

```bat
bin\AutoHotkey64Console.exe ^
    /Headless ^
    /ErrorStdOut ^
    /CrashLog=C:\logs\ahk.log ^
    /StdErrFile=C:\logs\ahk.stderr ^
    your_script.ahk
```

### Self-contained script that logs everything

```ahk
#Requires AutoHotkey v2.1-alpha.29
#CrashLog C:\logs\ahk.log
#EnableEval

; Now Eval() works and any uncaught error lands in C:\logs\ahk.log.
result := Eval("1 + 2")
Print("result is " result)
```

### Interactive REPL (manual session)

For a terminal or an agent's stdin pipe, use the `repl` subcommand (§16). This
`InputBox` loop is a GUI alternative; it opens a dialog per line, so do not run
it unattended.

```ahk
#Requires AutoHotkey v2.1-alpha.29
#EnableEval

Loop {
    line := InputBox("expr>", "REPL")
    if line.Result != "OK"
        break
    try
        Print(line.Value " = " (Eval(line.Value) ?? "<unset>"))
    catch SyntaxError as e
        Print("syntax error: " e.Message)
    catch as e
        Print(e.__Class ": " e.Message)
}
```

### Diagnose a script that mysteriously exits with code 10 in production

Add to the top of the script:

```ahk
#CrashLog C:\ProgramData\YourApp\ahk-crash.log
```

Inspect the log file after the next crash. The `[ERROR]` record will tell you the type, message, file, line, what, extra, and stack.

---

## 14. What's NOT in v1

These are reasonable next steps but were intentionally left out to keep v1 focused:

- Log rotation / size limits
- JSON output format option for the crash log
- Network / syslog destinations
- Stdout capture (only stderr is mirrored)
- `#StdErrFile` directive
- Runtime API: a writable `A_CrashLogPath` so scripts can change the path mid-run
- Separating `Critical` vs `Fatal` into distinct exit codes
- Customizable timestamp format / timezone
- Compression / encryption
- An `Exec(stmts)` BIF for multi-statement evaluation (currently `Eval` is single-expression only)
- Postfix cache for hot `Eval` paths
- Wiring the MCP debugger's `evaluate` tool to use `Eval` instead of DBGp's eval
- Filling `[FATAL]`'s `LastFile` / `LastLine` / `LastHotkey` placeholders with safe accessors

If any of these matter, they're all single-purpose follow-up tasks rather than v1 redesigns.

---

## 15. Where this is documented in the repo

- **Specs** — `docs/superpowers/specs/2026-05-12-eval-builtin-design.md`, `docs/superpowers/specs/2026-05-13-crashlog-design.md`, `docs/superpowers/specs/2026-06-12-repl-mode-design.md`
- **Plans** — `docs/superpowers/plans/2026-05-12-eval-builtin.md`, `docs/superpowers/plans/2026-05-13-crashlog.md`
- **CLAUDE.md** — high-level project orientation
- **README.md** — top-level fork overview
- **examples/Alpha29_Example.ahk** — runnable showcase of upstream alpha.29 features

The specs are the authoritative reference for design decisions; the plans break the work into TDD tasks; this `updates.md` is the user-facing summary.

---

## 16. `repl` subcommand — interactive / pipe-driven eval session

A read-eval-print loop built on the `Eval` machinery (§1). One process holds live
interpreter state: evaluate expressions in milliseconds, build and poke GUIs
interactively, and drive it all from a terminal or an agent's stdin pipe.

```bat
bin\AutoHotkey64Console.exe repl                       :: bare session (synthetic empty script)
bin\AutoHotkey64Console.exe repl script.ahk            :: load script, run auto-execute, then REPL
bin\AutoHotkey64Console.exe repl /Diag=json script.ahk :: JSON result lines on stdout
```

Use the console engine: the session reads stdin and writes stdout, so the shell
must stay attached. From Git Bash write `repl --diag=json`.

### Semantics

- Global flags can appear before or after `repl` (also `check`, `test`, and `mcp`),
  before the optional script. Arguments after the script remain script arguments.
- One expression per line; comma compounds work (`x := 1, y := 2`). Expressions are
  evaluated in **global scope**, so the loaded script's globals, functions and classes
  are all reachable.
- The session starts **after** the auto-execute section finishes. Hotkeys, timers and
  GUI events keep firing between (and during) evaluations — each line runs as a normal
  pseudo-thread.
- `Eval()` is implicitly enabled (`g_AllowEval`), `#SingleInstance` is forced off, and
  the script is treated as persistent for the lifetime of the session.
- Recoverable errors do not end the session. The REPL acts as an implicit try/catch: parse
  errors and runtime errors print one line and the loop continues, with prior state
  intact. (`SyntaxError: Missing operand.` on stderr in text mode.)
- EOF or `.exit` → clean exit `0`. `ExitApp(n)` typed into the session exits with `n`.
- Interactive text consoles get a banner and a `>>> ` prompt; piped stdin and JSON
  mode get neither. An initial UTF-8 BOM is accepted; malformed UTF-8 input yields
  an error result and leaves the next input available.
- Meta-commands: `.exit`, `.help`.

### Output

Text mode: the expression's value prints to stdout; an empty string prints an empty line,
while an unset result (and a blank input line) prints nothing; objects print as one line of
`Inspect` JSON (§18, depth 1, at most 50 items per list), such as
`{"type":"Object","properties":{"a":1}}`; errors print one line to stderr.

JSON mode (`/Diag=json`): one stdout result per input line, including blank lines,
`.help`, and `.exit`. Ordinary script stdout is redirected to stderr before the
host script loads; this covers `Print`, `FileAppend`, and `FileOpen`. Results are
ordered with input and use dynamic, length-aware serialization. Explicit
`ExitApp` or a fatal process failure may terminate before a result can be emitted.

```json
{"kind":"result","ok":true,"type":"Integer","value":"42"}
{"kind":"result","ok":false,"type":"SyntaxError","value":"Missing operand."}
{"kind":"result","ok":true,"type":"Unset","value":""}
```

### Example session

```text
>>> x := 10
10
>>> x * 4
40
>>> g := Gui("+AlwaysOnTop", "Live"), g.Show("w200 h80")
>>> g.BackColor := 0x202020
2105376
>>> .exit
```

### v1 limitations

- Single-line expressions only (no multi-line blocks; use commas or load a script).
- No `ToString` dispatch for object results: they print as `Inspect` JSON, never
  through the object's own `ToString`.
- An expression longer than 16,384 UTF-16 code units is rejected with
  `ValueError: Eval expression exceeds the 16384-character limit.` on stderr, and
  the session continues with the next line.
- Scratch expression allocations remain in the process heap until exit; very long
  sessions still need a separate resource-use review.

Implementation: `source/console_repl.cpp` (stdin reader thread, mailbox,
`Script::ReplDrainInput`), dispatch via `AHK_REPL_INPUT` in `MainWindowProc`
(`source/script2.cpp`), and `ConsoleEval::Evaluate` in `source/console_eval.cpp`,
shared with the `Eval` BIF. Design: `docs/superpowers/specs/2026-06-12-repl-mode-design.md`.
Tests: `tests/test_console_repl.py` (in the gate) and `tests/test_repl.sh` (bash
under WSL; see §11). Run the aggregate checks with
`python tests/run_console_gate.py bin/AutoHotkey64Console.exe`.

---

## 17. `/Coverage=` — LCOV line coverage from the interpreter

Zero script instrumentation: the parser already knows every executable line
(that is "lines found") and the interpreter already passes every line through
one dispatch point before executing it (that is "lines hit"). `/Coverage=`
connects the two and writes a standard LCOV tracefile at exit.

### Enabling it

```powershell
bin\AutoHotkey64Console.exe /Headless /Coverage=coverage\tests.lcov test tests\run.ahk
```

From Git Bash:

```bash
./bin/AutoHotkey64Console.exe --headless --coverage=coverage/tests.lcov test tests/run.ahk
```

A missing report directory is created first, every level of it, for an
absolute or relative path with either separator, so no `mkdir` step is
needed. When the report still cannot be written (a path under an existing
file, or one that names a directory), one line on stderr names the report and
the Win32 error:

```text
Coverage report "C:\work\blocker.txt\sub\tests.lcov" not written: could not create its directory (Win32 error 183: Cannot create a file when that file already exists.)
Coverage report "C:\work\isdir" not written (Win32 error 5: Access is denied.)
```

Under `/Diag=json` that line is a schema-2 record with `"severity":"warning"`,
`"type":"OSError"`, `"code":0` and the report path in `extra`, and
`/StdErrFile` mirrors it. The exit code is the script's own either way (0 for
a passing `test`). `qa/tests/test_coverage_missing_dir.ahk` pins both cases.
Engines before `ec684fd0` (§22) wrote nothing and printed nothing here.

`--coverage=<path>` is accepted too. A relative path is resolved against the
working directory at launch, before the script can `SetWorkingDir`. When the
flag is absent the per-line cost is one predictable branch on a global bool.

### File format

One record per source file that contributed at least one executable line
(the main script, every `#Include`, every `#Module` file):

```text
SF:C:\lib\Async.ahk
DA:12,1
DA:13,0
LF:2
LH:1
end_of_record
```

- `DA:<line>,<hits>` — one entry per executable source line. A line holding
  several statements (`if x {`) is one entry.
- Lines that never reach the dispatch point are not reported at all, so they
  cannot drag the number down: `else`, `catch`, `finally`, `case`, bare braces,
  function and class headers, and the loader's synthetic end-of-module line.
- `while` and `until` count once per condition evaluation; loop bodies count
  once per iteration.
- `LF`/`LH` are the found/hit totals for that file.

### When it is written

The whole file is rewritten (open-write-flush-close, like the crash log) at
every exit path: normal end of script, `ExitApp(n)`, uncaught error (exit 10),
test failure (exit 14), the SEH fatal filter (exit 11) and Ctrl+C / console
close (exit 130). A test that crashes still leaves the data gathered up to
that point. A parse failure writes nothing, because nothing ran.

### Merging and reporting

`tools/lcov_summary.py` sums `DA` records across any number of tracefiles,
prints a per-file table, writes a merged tracefile, and emits a shields.io
endpoint JSON badge:

```bat
python tools\lcov_summary.py "coverage/**/*.lcov" --include "^tests/" --out coverage\merged.lcov --badge coverage\badge.json
```

`qa/run.ahk` launches one process per test; set `AHK_QA_COVERAGE_DIR=<dir>`
and every child writes its own `<test>_<pid>_<n>.lcov` there for the merge
(the runner creates that directory itself).
Any LCOV consumer (Codecov, `genhtml`, VS Code Coverage Gutters) reads the
files directly.

### Not covered (by design)

- Branch (`BRDA`) and function (`FN`/`FNDA`) records.
- Lines executed by `Eval()` — they have no source line.
- A `#Coverage` directive; the flag is a launcher concern like `/Debug`.

---

## 18. `Inspect(Value, Depth := 2, MaxItems := 100)` — live-object inspector

Returns a JSON string describing a value the way a debugger's variable pane
would, without running any script code. The same serializer describes object
results in the REPL (`repl` prints `{"type":"Gui.Button",...}` instead of
`<Gui.Button object>`).

```autohotkey
g := Gui()
btn := g.AddButton("w200", "Save")
Print(Inspect(btn, 1))
```

```json
{"type":"Gui.Button","properties":{},"getters":["Text","Type","Enabled","Visible",...],
 "setters":["Text","Enabled","Visible",...],"methods":["Focus","Move","OnEvent",...]}
```

### Shape

| Key | Present for | Meaning |
|---|---|---|
| `type` | everything | `Type(Value)` |
| `value`, `length` | primitives at top level | the value; `length` for strings |
| `properties` | any object | own **value** properties, serialized |
| `getters` / `setters` / `methods` | any object | names of dynamic members, own and inherited up to (excluding) `Object.Prototype` |
| `typed` | struct-like objects | names of typed fields (values need a read, so they are listed only) |
| `class` | class objects | the class name (`Widget`), static values appear under `properties` |
| `length`, `items` | `Array` | `null` for holes |
| `count`, `entries` | `Map`, `JSON.Object` | `[key, value]` pairs in stored order (keys of any type) |
| `name`, `minParams`, `maxParams`, `variadic` | `Func` | signature |
| `truncated` | any node | `Depth` exhausted at this node, or a list was cut at `MaxItems` |
| `circular` | any node | this object is already open further up |

Nested primitives are inlined as JSON values; nested objects are descriptors.
`Depth` is clamped to 0…1000 (the JSON nesting limit) and `MaxItems` to ≥ 1.
`MaxItems` also caps each `getters` / `setters` / `methods` name list. Getters are never evaluated:
evaluating one could run arbitrary script, so a value that only exists behind a
getter appears by name only. Read it explicitly if you need it.

---

## 19. `ProcessPipe(Command, Args?, WorkingDir?)` — native child-process pipes

A child process with UTF-8 `stdin`/`stdout`/`stderr` pipes, no console window,
and a job object with kill-on-close: releasing the object or calling `Kill()`
terminates the child and everything it spawned.

```autohotkey
p := ProcessPipe("codex", ["app-server"])
p.SendLine(JSON.Stringify({method: "initialize", id: 1, params: {}}))
reply := JSON.Parse(p.ReadLine(30))      ; seconds; throws TimeoutError
p.Close()                                ; EOF to the child
Print("exit {}", p.Wait(5))
```

| Member | Effect |
|---|---|
| `ProcessPipe(Command, Args?, WorkingDir?)` | `Args` is an Array (each item quoted for `CommandLineToArgvW`), a raw string appended verbatim, or omitted (`Command` is the full command line). Throws `OSError` if the process cannot start. |
| `Send(Text, Timeout?)` / `SendLine(Text, Timeout?)` | Write UTF-8 to stdin; `SendLine` appends `\n`. The write is overlapped and the child's output keeps being drained while it is pending, so a child busy writing cannot deadlock the script. `TimeoutError` after `Timeout` seconds (omitted = wait); the child may have received a prefix. |
| `ReadLine(Timeout?)` | Next stdout line without its line ending. Waits up to `Timeout` seconds (omitted = until data or exit); `TimeoutError` on expiry; `""` at EOF (check `AtEOF`). |
| `Read(Timeout?)` | Everything buffered on stdout. Without `Timeout` it returns immediately (possibly `""`); with one it waits for at least one character. |
| `ReadStdErr()` | Everything buffered on stderr, then clears it. |
| `Wait(Timeout?)` | Blocks until exit; returns the exit code; `TimeoutError` on expiry. |
| `Close()` | Closes stdin so a child reading to EOF finishes. |
| `Kill()` | Terminates the job (process tree). |
| `PID`, `Running`, `ExitCode` (`-1` while running), `AtEOF` | State. |

While waiting, the script's timers, hotkeys and GUI events keep running
(`MsgSleep`, like `WinWait`). Both pipes are drained during every wait and
during every pending write, so a child that floods stderr cannot deadlock a
`ReadLine` on stdout and a child that floods stdout cannot deadlock a `Send`.
Pipe buffers are 1 MB; a busy child is drained continuously. Incomplete UTF-8
sequences at a chunk boundary are held until the next read.

`File.AtEOF` is unreliable on a pipe inside the *child* (it reports true while
the pipe is momentarily empty). A child reading its stdin to the end should
loop on `ReadLine()` until it returns `""`.

---

## 20. `/Trace=json` — statement events for agents

`/Trace` keeps its text form. `/Trace=json` emits one object per executed
statement on stderr, ready for a harness to consume alongside `/Diag=json`:

```json
{"event":"statement","file":"C:\\app\\App.ahk","line":27,"function":"SaveRecord","thread":1,"text":"recordCount += 1"}
```

`function` is empty at top level; `thread` is the count of pseudo-threads
alive when the statement ran (1 = auto-execute, more inside hotkeys/timers).
Unknown formats exit 64.

---

## 21. Native MCP tools: `check`, `run`, `test`

`AutoHotkey64Console.exe mcp` now covers the whole check / run / test loop without a
Node or Python bridge. Each tool spawns this same executable in a child
process (`/Headless /Diag=json`), captures both streams, and returns every
stderr line that parses as a diagnostic:

| Tool | Arguments | Result |
|---|---|---|
| `check` | `file`, `cwd?`, `timeout_ms?` | `ok`, `exitCode` (0/13), `diagnostics[]`, `stdout`, `stderr` |
| `run` | `file`, `args?[]`, `cwd?`, `timeout_ms?` | same plus `timedOut`; the process tree is killed at `timeout_ms` (default 30000, max 600000) |
| `test` | as `run` | `exitCode` preserves explicit script exit codes. Normal pass returns 0, uncaught error 10, parse error 12, persistent script or execution failure 14 (§7). |

`diagnostics[]` items are the engine's schema-2 diagnostic objects (`type`,
`message`, `file`, `line`, `column`, `stack`, …); for an uncaught error,
`file`, `line` and `source` follow `Error.File` and `Error.Line` when they
name a loaded line, and the throw site otherwise (§23). A persistent script
under `run` is reported with `timedOut: true` rather than hanging the server.

---

## 22. Engine fixes of 2026-10-08

Four behavior changes from `fix/engine-bugs`, merged at `4e9349b5` (CI runs
37801628398 and 37807040408). Engines built before them, such as revision
`f7712ec15171` (the alpha.33 engines, no longer kept in `bin/`), behave as each "Before" line says.

### Debugger connection notices (`76973889`, `f14d7427`)

A `/Debug` session that cannot connect, or whose client goes away, no longer
opens a modal box. The script continues without the debugger and prints one
line on stderr:

```text
Debugger error: Could not connect to localhost:9001; continuing without the debugger.
Debugger error: Connection to localhost:9001 lost; continuing without the debugger.
```

The client is the `host:port` passed to `/Debug`, or `stdio` under
`/Debug=stdio` (for example when stdin closes). A DBGp `detach` prints
nothing. Under `/Diag=json` the line is one schema-2 warning record instead:

```json
{"kind":"diagnostic","format":"json","schema":2,"severity":"warning","type":"Warning","code":0,"message":"Could not connect to localhost:9001; continuing without the debugger.","extra":"localhost:9001","what":"Debugger","file":"","line":0,"column":0,"source":"","stack":""}
```

The notice goes out like other diagnostics: in the `/ErrorStdOut` encoding,
ending in LF, and mirrored by `/StdErrFile`. It does not change the exit code.
A refused localhost port is reported after about 2 seconds.

Before: when nothing listened, `SocketTransport::Connect` showed an
Abort/Retry/Ignore box, and `Debugger::FatalError` then showed a Yes/No
"Continue running the script without the debugger?" box; a lost connection
showed the Yes/No box. Both appeared even under `/Headless`; only
`/Debug=stdio` printed the text.

Both boxes are now reached only when errors do not go to stderr
(`/Debug=stdio`, `/ErrorStdOut` and `/Headless` each send them there). This
fork turns `/ErrorStdOut` on by default in both builds, so in practice no
build prompts: a GUI `AutoHotkey64.exe` session whose debugger is missing or
dies continues silently, and only `/StdErrFile` shows the notice. Test:
`tests/test_debugger_fatal.py`.

### `JSON` cannot be constructed; `JSON.True`/`False`/`Null` are read-only (`7b1a23b6`)

| Expression | Now | Before |
|---|---|---|
| `JSON()`, `JSON(1, 2, 3)`, `X()` for `class X extends JSON` | `TypeError` "JSON cannot be constructed. Use JSON.Parse() to create a JSON.Object." | A fake `JSON.Object` whose `Set`, `Count` and `Keys` could crash the process |
| `(Object.Call)(JSON)`, `(Object.Call)({Prototype: JSON.Prototype})` | `ValueError` "Invalid base." | The same fake object |
| `JSON.True := 5` (also `False` and `Null`, and on a subclass) | `Error` "Property is read-only." | Replaced the singleton, so native-mode values no longer matched it |

`v is JSON` still identifies a parsed `JSON.Object`. The singletons are now
getter properties (`JSON.True.Get` and so on), so `Inspect(JSON)` lists them
under `getters`, `JSON.Stringify(JSON)` skips them, and `JSON.OwnProps()`
calls the getters. `DefineProp` and `DeleteProp` can still replace or remove
them, as with any built-in member; Parse and Stringify keep using the
originals. Test: `qa/tests/test_json_class.ahk`.

### `/Coverage=` creates the report directory (`ec684fd0`)

A missing directory is created, and a report that still cannot be written is
named on stderr with its Win32 error (a warning record under `/Diag=json`);
§17 has the text and the record. The exit code is unchanged. Before: nothing
was written and nothing was printed. Test:
`qa/tests/test_coverage_missing_dir.ahk`.

### `Check()` reports the error, not an earlier warning (`47bc3fcb`)

`Diagnostics[1]` is built from the first `error` or `critical` record in
`Raw`; the first record of any severity is used only when none is an error.
`Raw` still holds every record.

```autohotkey
r := Check("x := neverAssigned`nGoto NoSuchLabel`n")
d := r.Diagnostics[1]
Print("{} {} line {}: {}", d.Severity, d.Code, d.Line, d.Message)
; error 13 line 2: Label not found in current scope.
```

Before: the first record won, so the VarUnset warning that load prints before
a missing `Goto` label or a `break` outside a loop came back as
`Severity` "warning", `Code` 0. Test: `qa/tests/test_check_severity.ahk`.

## 23. DBGp property data arrives intact (2026-10-09)

`property_get` and `property_value` return long and non-BMP string values
exactly, over sockets and `/Debug=stdio` alike. Two defects in
`Debugger::WritePropertyData` (`source/Debugger.cpp`), both also in upstream
alpha.33 and v2.0, are fixed:

- The UTF-8 sizing loop tested each UTF-16 unit for a surrogate pair without
  skipping the low surrogate, so a pair counted as 4 + 3 bytes: the `size`
  attribute was wrong for any emoji or other non-BMP character (three emoji
  reported `size="21"` for 12 bytes), and a `-m` limit that fell on a pair
  cut it in half, which arrived as U+FFFD. The loop now steps past the low
  surrogate it has counted, so `size` is the UTF-8 byte count and a limit
  sends the longest prefix of whole characters that fits.
- The UTF-8 scratch copy sat at the response buffer's tail only as far from
  the write position as the buffer's doubling happened to leave, while
  base64 encoding writes 4 bytes for every 3 it reads. When the buffer had
  grown to just the reserved size the output overtook the input and the data
  was corrupted from some offset on (a 90000-byte value from byte 32721, a
  180000-byte one from 65925, while 100000 bytes arrived intact). The
  reservation now includes the UTF-8 size, so the scratch copy lies beyond
  the encoded data's end.

Before: as described in each item. Test: `tests/test_debugger_property_data.py`,
which drives `/Debug=stdio` with a breakpoint and checks each value's `size`
and base64-decoded data against the same string built in Python.
---

## 24. Engine fixes of 2026-10-09

### Uncaught-error report resolves `Error.File` and `Error.Line`

The uncaught-error report (the stderr text, the `/Diag=json` record and the
GUI dialog) shows the line the thrown object names when its own `File` and
`Line` resolve to a loaded line, and the throw site otherwise. `e :=
Error("m")` on line 3, thrown on line 6, is reported at line 3 (`line` 3,
`source` the `Error(...)` line; the call stack still ends at line 6). A
`File` that is not loaded, a `Line` with no code, a missing `File`, a dynamic
`File` property (it is never invoked) and a non-object value all report the
throw line. The exit code is 10 in every case.

Before: `Script::ShowError` (`source/error.cpp`) handed `GetLine` the last
token it had read, `Extra` or else `Message`, as the file name, so no source
file ever matched and the throw site always won; with neither property the
token was uninitialized, and `throw {File: A_LineFile, Line: 1}` from any
other line died with 0xC0000409 and printed nothing. Test:
`tests/test_runtime_regressions.py` (`test_uncaught_*`).

---

## 25. Engine fixes of 2026-10-09

### Diagnostic reports are never cut (`6690ba29`)

A `/Diag=json` record and the plain-text error report grow with their
content. `message` and `extra` carry the thrown `Message` and `Extra` whole,
however long, and the record stays one valid JSON line in the schema-2 field
order; the text report keeps its `Specifically:`, source-context and
`Call stack:` lines after a long message, and `/StdErrFile` mirrors the whole
record. `stack` is unchanged: it follows `Error.Stack`'s 2048-character cap
and ends in `... N more` when frames are dropped.

```autohotkey
throw Error(StrReplace(Format("{:030720}", 0), "0", "0123456789"))  ; a 307200-character message
```

Under `/Diag=json` that is one 307782-byte line whose `message` parses back
to the full 307200 characters; without it, the report's header line carries
the whole message and `Specifically:`, the source lines and the call stack
follow.

Before: every escaped JSON field was cut at 16384 characters and the text
report at 87298, silently, so a long message came back shortened and the
text report lost everything after it. The records were also assembled in
stack buffers of up to 175 KB on every error path; they are heap strings
now. Test: `tests/test_runtime_regressions.py`
(`test_diag_json_record_keeps_a_300kb_message` and the four cases after it).

### `Eval` `SyntaxError` carries `What`, `Extra` and `Stack` (roadmap Track C item 5)

`ConsoleEval::Evaluate` (`source/console_eval.cpp`) used to build the
`SyntaxError` by hand with only `Message`, `File`, `Line` and `Column`. It now
takes the parser's `Message` and `Extra` and rebuilds the object through
`Line::CreateRuntimeException` with the `SyntaxError` prototype, the path every
built-in function's runtime error takes, so `Error.__New` fills `What`
(`"Eval"`, the throwing built-in), `Extra` (the token or source fragment the
parser reported) and `Stack` (the script call stack at the `Eval` call);
`File` (`"_Eval"`), `Line` (0) and `Column` (0) are then set as before.

```autohotkey
#EnableEval
try Eval("1 + + +")
catch Error as e
    Print("{} {}: {} near '{}'`n{}", Type(e), e.What, e.Message, e.Extra, e.Stack)
; SyntaxError Eval: Missing operand. near '+'
; C:\...\script.ahk (3) : [Eval] Eval("1 + + +")
; C:\...\script.ahk (3) : [] Eval("1 + + +")
; > Auto-execute
```

Before: `e.What`, `e.Extra` and `e.Stack` threw `PropertyError` (`This value
of type "SyntaxError" has no property named "What".`), so a generic
`catch Error as e` logger had to guard them with `HasProp`. Unchanged: the
uncaught-error report of an `Eval` outside `try`, `Check()` records, and the
REPL's `SyntaxError` line, which prints only the type and message. Test:
`tests/test_eval.ahk` section I.

## 26. `/Headless` answers script dialogs; DBGp `eval` (2026-11-16)

### `/Headless` answers `MsgBox`, `InputBox`, `FileSelect` and `DirSelect`

Under `/Headless`, and so under `check` and `test`, these no longer open a
window. Each is answered as pressing Enter would and reported on stderr:

| Call | Answer |
| --- | --- |
| `MsgBox` | its default button: `OK`, `Yes`, or the `Default2`/`Default3` button |
| `InputBox` | `{Result: "OK", Value: <the Default argument, or "">}` |
| `FileSelect` | `""`, or an empty Array with `M` (as Cancel) |
| `DirSelect` | `""` (as Cancel) |

```text
C:\s\x.ahk (3) : ==> Headless MsgBox "Confirm" answered Yes: Delete it?
```

Under `/Diag=json` the report is one record per dialog:
`{"kind":"dialog","format":"json","schema":2,"dialog":"MsgBox","title":"Confirm","text":"Delete it?","result":"Yes","file":"C:\\s\\x.ahk","line":3}`.
A `Gui` still opens and keeps the script running. `--capabilities` lists
`"headlessDialogs": true`.

Before: `/Headless` only turned error and warning dialogs into stderr text, so
an unattended run blocked on the first `MsgBox` until something killed it.
Tests: `tests/test_runtime_regressions.py` (`test_headless_dialogs_*`).

### DBGp `eval`

`eval -i ID [-p PAGE] -- BASE64(EXPRESSION)` evaluates an AutoHotkey
expression with the fork's `Eval`, in the scope of the function the script is
paused in (the global scope outside any function), and answers with one
`<property>` as `property_get` does. A syntax error, or anything the expression
throws, answers `<error code="206"><message>...</message></error>` with the
exception's message, and the script stays paused. `#EnableEval` is not needed:
a debugger client can already read and set any variable. As with the `Eval`
BIF, assigning to a new name inside a function creates a local there.
`feature_get -n eval` reports it, and `--capabilities` lists `"dbgpEval": true`.
Upstream answers `eval` with error 4 (unimplemented command). Tests:
`tests/test_debugger_eval.py`.

## 27. Engine fixes of 2026-11-16

- **`FileRead` of an empty file** returns `""`. Under a top-level v2.1
  `#Requires` it threw `UnsetError` "No value was returned.". `RAW` still
  returns an empty Buffer.
- **JSON `AllowTopLevelScalar: false`**: `Parse`, `Validate` and `ParseAt`
  report the rejected scalar where it starts (`"\n\n   42"`: line 3, col 4,
  pos 6), and `ParseAt` moves `Pos` past it so a catch-and-continue loop reads
  the next record. Before: line 1, col 1, pos 1 (`Validate`: the position
  after the value), and `Pos` stayed put.
- **`ParseAt` error positions** count lines and columns from the start of
  `Text`; the line was counted from `Pos`.
- **JSON `MaxDepth`** counts containers in `Parse` and `Validate` as
  `Stringify` does, so whatever parses under a limit also serializes under it.
  Before, `[[]]` parsed under `MaxDepth: 1` and 257 nested arrays under the
  default 256, and neither would serialize.
- **`source_outline` / `workspace_symbols`** find fat-arrow functions and
  functions whose default parameters hold parentheses or quoted strings.
- **`/Debug=stdio` with no reader on stdout**: the failed init packet is
  noticed (a failed flush was ignored, so the engine waited on stdin and never
  ran the script), and it prints one notice, not two.
- **Crash log**: each `Error.Stack` line is indented under `  Stack:` and ends
  in LF; the stack was written raw, unindented and CRLF-terminated.

## 28. Engine speed, stack size and build changes (2026-12-21)

Behaviour is unchanged unless noted. Times are against the alpha.41 merge build
on one machine; `tools/bench_runtime.ahk` repeats the JSON and pipe cases.

| Case | Time saved |
|---|---|
| `JSON.Validate` on numbers | 64-82% |
| `JSON.Parse` | 11% (floats) to 42% (integers) |
| Building a long string with `.=` or `x := x . y` | 55-60% |
| `RegExMatch` with the same pattern in a loop | 31-36% |
| `ProcessPipe.ReadLine` of one 32 MB line | 70% |

- **Recursion**: CMake builds reserve the 4 MB stack that the Visual Studio
  project always had. A script function can call itself about 1,390 deep, up
  from 340. A regex that recurses too deeply raises an `Error` whose `Extra` is
  `-21` instead of ending the process with exit code 11, and it can match about
  3.5 times as much text before that.
- **Regular expressions** are JIT-compiled the second time a pattern is used.
  JIT code has a 32 KB stack; a match that needs more runs in the interpreter,
  so the second use of a pattern accepts whatever the first did. Patterns with
  callouts are never compiled. `qa/tests/test_regex_jit.ahk` pins this.
- **Memory**: a variable built up with `.=` may hold up to twice the memory its
  text needs (1.5 times above 16 MB). Assigning it to another variable copies
  only the text.
- **Native MCP `workspace_symbols`** skips `.git`, `node_modules`, `CMakeFiles`
  and `__pycache__`.
- **`--version`** adds `-dirty` as soon as a tracked file differs from the
  commit. The revision used to be read only when CMake configured, so an engine
  built from edited but unstaged source named a clean commit.
- **Test runners** work in parallel: `tests/run_console_gate.py --jobs N`
  (`AHK_GATE_JOBS`), `tools/check_all.py --jobs N` (`AHK_CHECK_JOBS`), and
  `AHK_QA_JOBS` for `qa/run.ahk`. Set them to 1 to diagnose a failure.

## 29. Console reliability (2026-12-11)

- `test` preserves explicit `Exit(n)` codes and reports the corresponding verdict.
  Parse-only switches combined with execution commands return usage error 64.
- `/Trace` alone keeps dialogs interactive. Add `/Headless` to answer them automatically.
- `Check` reports an embedded U+0000 at its source location before starting a child.
  Long diagnostic fields retain the full text within the existing 8 MiB capture limit.
- JSON object access rejects keys containing U+0000. The new `StrictNumberRange`
  option rejects overflow and nonzero numbers rounded to zero. The default is unchanged.
  After rejecting a well-formed top-level number, `JSON.ParseAt` advances to the next record.
- `Print`, string formatting, debugger stdout and UTF-8 pipe messages preserve
  embedded U+0000. MCP rejects U+0000 in process arguments, paths and working directories.
- `ProcessPipe` polls can collect up to 1 MiB of queued data per stream. Buffered
  line reads track consumed text and compact periodically. Waits still use short pump
  intervals to service timeouts and messages.
- Outlines recognize static methods and ignore hotkey syntax in comments and strings.
  QA reports preserve multiline failures and source locations in console and JUnit output.
- The version string and numeric Windows version both come from `AHK_VER_ALPHA` and its
  siblings in `source/ahkversion.h`.
  Record the actual build with `tools/describe_console.py` when comparing results.

### Reproducing the pipe benchmark

Run both commands for each executable, keeping the JSON and timing files together.
The benchmark verifies total length and EOF. It measures buffered reads after the child
exits, with three samples for each line count. Each line contains 100 ASCII characters and LF.

```powershell
$engine = 'bin\AutoHotkey64Console.exe'
python tools\describe_console.py $engine engine.json
& $engine /Headless tools\bench_process_pipe.ahk | Tee-Object timings.txt
```

## 30. `check` for many files, `--strict`, `--timeout` and `-e` (2026-12-21)

### `check path...`

`check` looked at its first argument only. `check good.ahk broken.ahk` printed
`CHECK PASS` and returned 0, so a wildcard that Git Bash had expanded passed no
matter what the other files held. It now checks everything it is given:

```powershell
ahk check src tests\run.ahk          # a folder is searched for .ahk files
ahk check lib\*.ahk --diag=json      # options may follow the paths
```

- Folders are searched to any depth, except for dot-folders, `node_modules` and
  junctions. A folder's own files come first, then its subfolders, in name order.
- Each file gets an engine process of its own, up to 16 at a time. Diagnostics
  keep the order of the files, on the streams a single check would use.
- One verdict ends the output: `CHECK PASS (12 files)` or `CHECK FAIL (1 of 12)`,
  or with `/Diag=json` `{"kind":"check","status":"fail","files":12,"failed":1}`.
  A file named more than once counts once.
- The exit code is 13 if any file fails. A folder or wildcard with no `.ahk`
  files fails too, because passing would hide a mistyped path.
- One existing file still reports exactly as before: `CHECK PASS`, no count.
- An unknown option after the filename is a usage error (64); it used to be
  ignored as a script argument.

### `check --strict`

A call to a function that does not exist is only a warning
(`This global variable appears to never be assigned a value.`), so `check`
passes it. With `--strict` any warning returns 13 and the verdict is
`CHECK FAIL (warnings: 1)`. Warnings that the script turns off with `#Warn` do
not count.

### `run --timeout=SECONDS`, `test --timeout=SECONDS`

Stops a script that hangs, wherever it is: in a loop, blocked in a `DllCall`,
waiting for events, still reading its source from stdin, or in an `OnExit`
callback. It reports the line that was running and exits 124, the code that
`timeout(1)` uses:

```text
C:\repo\tests\hang.ahk (3) : ==> Timed out after 5 s.
          1| F() {
          2|     Loop
        > 3|         Sleep(50)
TEST FAIL (timed out)
```

`/Diag=json` gives one record of type `TimeoutError`. `/Coverage` and `/CrashLog`
(`reason=Timeout`) are still written, and processes started with `ProcessPipe`
end with the script. `OnExit` callbacks do not run.

### `-e code`

Runs code without a file. Repeat `-e` to add lines; the rest of the command line
goes to `A_Args`:

```powershell
ahk -e "Print(A_Args[1])" hello
ahk -e "#Requires AutoHotkey v2.1-alpha.40" -e "Print(JSON.Stringify({a: 1}))"
```

It works with `run`, `test`, `check` and `repl`, where it loads definitions for the
session. The script is named `*`, as one read from stdin is, but stdin stays free
for the script to read. Use single quotes inside the code: Windows PowerShell 5.1
strips inner double quotes. This is not `--eval`, which enables the `Eval`
function.

Tests: `tests/test_console_check.py`.
