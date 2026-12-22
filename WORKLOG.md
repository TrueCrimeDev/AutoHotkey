# AutoHotkey Fork — Autonomous Loop WORKLOG

**Goal:** grow this fork's verification layer — a real interpreter
regression suite, empirically verified alpha docs, and runnable examples —
so interpreter work (local and upstream merges) lands on proof instead of
hope.

**Loop rules recap:** no git commits/pushes/branch switches ever; additive
work preferred; source/ edits require a failing-first regression test and a
green `build.bat` rebuild; leave the tree green.

**How to run things:**
- Interpreter: `bin\AutoHotkey64.exe /ErrorStdOut <script>` — console
  build, stdout works headless, exit codes propagate. Source is at
  `2.1-alpha.31+Console`; `bin\` is still the alpha.30 build until rebuilt
  (`bin_harness\AutoHotkey64Harness.exe` carries alpha.31).
- Build (only after source/ changes): `build.bat` from repo root
  (mingw-w64 GCC via `C:\msys64`, ~static binary to `bin\`).
- Test suite: NONE YET (see Next). `tests/` holds 36 ad-hoc scripts,
  mostly manual crashlog/debugger experiments — do not treat them as a
  suite; many require interaction or intentionally crash.

**Known alpha facts (verified 2026-07-08 on 2.1-alpha.30+Console):**
- `Struct Name { x: Int32 }`: field types are class references
  (Int8/16/32/64, UInt8/16/32, Float32/64, IntPtr; no UInt64). The
  `i32`-style string shorthand is REMOVED (parses as undefined var, fatal
  at class init). Typeless size-only fields REMOVED. `StructFromPtr`
  REMOVED (auto `.Ptr` subclasses replace it, semantics undocumented).
- Instances expose `.Size` and `.Ptr`; DllCall takes struct instances
  directly for "ptr" args including output args; nested struct fields
  commit to the parent memory block.
- `Int32[4]` / array fields: `Struct.Array` types — 1-based, bounds-checked
  (0 and n+1 throw "Invalid index"), `.Length`, `.Ptr`, NOT enumerable.
- Fork-specific: variadic `Print(Fmt, Values*)` BIF to stdout; `"Void"`
  DllCall/ComCall/CallbackCreate return type.
- Type table source of truth: `source/script_object.cpp` (~line 4400).
- Reference material: `docs/alpha/v2.1-alpha.{20..30}.md`,
  `examples/Alpha30_Example.ahk` (current state), `examples/alpha22/`
  (numbered per-feature style), `updates.md`.
- A downstream consumer to keep green: the Win32Struct catalog at
  `..\NewLoop` (its `tests\run.ahk` exercises the Struct system end to
  end — 30 assertions; useful as an integration canary after rebuilds).

---

## Backlog

1. ~~**Unified regression runner**~~ **DONE (session 1)**: `qa/run.ahk` +
   `qa/Assert.ahk` — subprocess-per-test model (each spawned in its own
   process; FAIL vs CRASH distinguished; suite exit code = fails+crashes).
   `qa/README.md` documents usage. Kept out of `tests/`.
2. **Struct system regression tests**: sizes/alignment, nested commit
   semantics, array bounds/1-basing, `.Ptr` subclass behavior (probe +
   pin), DllCall output-arg `__Value` error propagation (alpha.30 fix).
3. **Language-change tests**: `(a?)()` / `(a?)[]` replacements, removed
   `a?.()` raising load-time errors, `!a ?? b` ambiguity rejection,
   `StrGet(x, 0)` returning String, unset-through-VarRef.
4. **`Print` BIF contract tests**: format dispatch on 2+ args, literal
   braces on single arg, `{1}` reuse.
5. **Verify docs/alpha claims**: one doc per session against the binary;
   annotate discrepancies; write missing notes for post-alpha.30 merges.
6. **Examples for alpha.23–.30 features** in the numbered alpha22/ style.
7. **Module system (`Import`)**: empirical tests for search-path rules
   (alpha.20 notes mention fixes); document what actually resolves.
8. **Crashlog/stderr-file directives**: turn the manual
   `tests/test_crashlog_*.ahk` experiments into asserted subprocess tests.
9. **Upstream tracking**: identify upstream (lexikos) remote/commit the
   fork last merged (updates.md mentions 34b17011); log a merge-delta
   checklist — investigation only, no fetch/pull.

## Sessions

### Session 1 (2026-07-09) — regression runner + first seed tests
- Built `qa/` verification layer (additive; no source/ changes):
  - `qa/Assert.ahk` — eq/truthy/falsy/throws(+msg substring)/noThrow;
    `Summary()` prints a parseable `qa: P passed, F failed` line and exits
    with code = failures (green standalone).
  - `qa/run.ahk` — **subprocess-per-test** runner. Globs `qa/tests/test_*.ahk`,
    runs each in its own process via `cmd /c … /ErrorStdOut … > tmp`, parses
    the summary line, and reports PASS / FAIL / CRASH. Chosen over NewLoop's
    single-process `#Include` model precisely so a test that dies at load time
    (parse error) is assertable, not fatal to the suite. Suite exit = fails +
    crashes.
  - `qa/README.md` — run + authoring docs.
- Seed tests, all facts empirically probed against `2.1-alpha.30+Console`
  first, then baked as asserts:
  - `qa/tests/test_struct.ahk` (16 asserts) — Struct sizes (PT=8, NEST=12,
    AR=16), field↔raw-memory backing, nested `pt.y` commits to parent at
    offset 8, `Struct.Array` 1-based + `.Length` + index 0/n+1 throw
    "Invalid index".
  - `qa/tests/test_language.ahk` (8 asserts) — `StrGet(ptr,0)`→empty `String`;
    `Format` `{}`/`{1}` reuse/`{2},{1}` order/single-arg-literal; `(fn?)()`
    invokes when set, `(unsetFn?)()` no-ops when unset.
- Verified the runner's three report paths with throwaway fail/crash tests
  (correct tallies, exit 2), then removed them. Final: **24 passed, exit 0**.
- Probed-and-rejected (don't re-add): `Struct` single-line
  `{ x: Int32, y: Int32 }` won't parse (fields need own lines); maybe-index
  `(arr?)[2]` and `arr?[2]` both parse-error; fat-arrow bodies can't write an
  outer/global var (use an object accumulator).
- Engine invocation gotcha: from the Bash tool, MSYS mangles leading-slash
  flags — prefix `MSYS2_ARG_CONV_EXCL='*'` so `/ErrorStdOut` survives.

**Next:** extend seeds — `Print` BIF stdout contract (needs a stdout-capture
harness, backlog #4), removed-syntax load-error asserts (spawn bad snippet as
child, assert nonzero exit — backlog #3), `.Ptr` subclass probes (#2).

### Session 2 (2026-07-09) — child-process harness + Print/removed-syntax seeds
- Added `qa/Harness.ahk` — `RunSnippet(src)` writes a snippet to a temp `.ahk`,
  runs it as its own process (same `A_ComSpec … /ErrorStdOut … >tmp 2>&1` form
  as `run.ahk`), returns `{ code, out }`; `SnippetOut(src)` is the stdout-only
  shortcut. This is the missing primitive for asserting on things the parent
  can't see: exact `Print` bytes, and load-time exit codes of bad snippets.
- `qa/tests/test_print.ahk` (9 asserts, backlog #4) — `Print` stdout contract,
  all probed against `2.1-alpha.30+Console` first:
  - line terminator is a **single LF** (no CR) even on Windows; `Print()` emits
    a lone LF; successive `Print`s concatenate.
  - **single-arg form bypasses Format**: `Print("{}")`→`{}`, `Print("{1}")`→`{1}`,
    literal braces survive.
  - 2+ args → first arg is a `Format` template: `{}` sequential, `{1}` reuse,
    `{2},{1}` reorder.
- `qa/tests/test_removed_syntax.ahk` (10 asserts, backlog #3) — load-time
  rejection of removed operators + survival of replacements:
  - removed `f?.()` → exit 12, "does not contain a recognized action".
  - removed `a?[i]` → exit 12, `Unexpected "?"`.
  - `!a ?? b` ambiguity → exit 12, `Unexpected "?"`.
  - replacements parse+run clean: `(f?)()` invokes when set (out `called`),
    `(g?)()` no-ops when unset and execution continues (out `after`).
- Full suite now **43 passed, exit 0** across 4 files.

**Next:** `.Ptr` subclass probes + DllCall output-arg `__Value` error
propagation (#2); crashlog/stderr-file directives as asserted subprocess tests
(#8); verify one `docs/alpha/*` doc against the binary (#5).

### Session 3 (2026-07-09) — `.Ptr` pointer-view subclass (backlog #2)
- Reverse-engineered the alpha.30 `.Ptr` mechanism (the StructFromPtr
  replacement) from `source/script_object.cpp` (`StructClass_Ptr` /
  `CreatePtrClass`, ~L1715–1796) + live probing, since it's undocumented:
  - `PT.Ptr` (property/getter) is an auto-generated **Class**; `PT.Ptr()` builds
    an instance that is just **8 bytes of pointer storage** (`.Size == 8`).
  - Overlay onto foreign memory by writing the target address into the view's
    own `.Ptr` storage: `NumPut("ptr", target, v.Ptr)`. Then `v.__Value`
    dereferences to a **live `PT` view**; writes through it commit to the
    pointed-to memory (verified via `NumGet` on the target).
- `qa/tests/test_struct_ptr.ahk` (12 asserts) pins that mechanism plus two
  alpha.30 fixes from `docs/alpha/v2.1-alpha.30.md`:
  - **`Struct.Ptr()` on the base class no longer crashes** — returns a
    `Struct.Ptr` instance.
  - **`view.__Value := unset` is now permitted** (no throw); read-back yields
    unset (default with `??`).
- **Probed-and-rejected (don't chase):** the DllCall output-arg `__Value`
  exception-propagation fix (alpha.30) could NOT be reproduced from AHK: a plain
  `"Ptr"` DllCall arg passes the struct's address and never triggers the
  `__Value` commit-back path, so no user-constructible snippet exercises it.
  Left unpinned rather than faking a green assert. Backlog #2's DllCall
  sub-item stays open.
- Full suite now **55 passed, exit 0** across 5 files.

**Next:** crashlog/stderr-file directives as asserted subprocess tests (#8);
verify one `docs/alpha/*` doc against the binary (#5); `Import`/module
search-path empirical tests (#7).

### Session 4 (2026-08-26) — WSL-launch robustness (interactive session)

(`qa/tests/test_crashlog.ahk` — 17 asserts, backlog #8 — landed in an
unlogged loop session between 3 and now.)

- `qa/run.ahk` + `qa/Harness.ahk`: **`A_ComSpec` is EMPTY when the engine is
  launched from WSL** (ComSpec isn't in the translated environment), so
  `RunWait` got a bare `/c …` and threw. Both now fall back to
  `A_WinDir "\System32\cmd.exe"`. (Children spawned *through* cmd.exe get
  ComSpec back — cmd sets it — which is why only the first hop broke.)
- Engine quirk found: **`FileRead` on a zero-byte file returns no value** on
  `2.1-alpha.30+Console` — a bare ternary over it dies with "No value was
  returned". Harness/runner now wrap the read in `try`. Backlog candidate:
  pin intended behavior with a qa test (upstream v2 documents "" for an
  empty file); check whether this is an alpha change or a fork regression.
- Suite green from WSL: **72 passed, 0 failed, 0 crashed** across 6 files.

### Session 5 (2026-09-08) — upstream v2.1-alpha.31 merge

- Merged upstream tag `v2.1-alpha.31` into `alpha` as `c73ae823` (23 upstream
  commits, range `34b17011..v2.1-alpha.31`, incl. the v2.0.27 merge). Single
  conflict in `source/script.cpp`: the fork had hoisted a `class_export_type`
  declaration above a `goto`; upstream removed the `export` parsing that fed
  it, so both the declaration and its assignment were dropped. Version bump in
  `cec42523` (`source/ahkversion.h`, `build_local.bat`); the engine now
  identifies as `2.1-alpha.31+Console` (`A_AhkVersion` probed).
- Verified with a mingw harness build to `bin_harness/AutoHotkey64Harness.exe`
  and `qa\run.ahk` on it: **615 passed, 29 failed, 0 crashed across 10 files**.
  All 29 failures are `test_json_regressions.ahk`, which pins JSON code parked
  in the user's stash (pre-existing, not merge-related); every committed suite
  is green. `tests/test_console_cli.py::test_numeric_file_version_matches_alpha31`
  passes against the harness (file version `2.1.0.31`).
- `bin/AutoHotkey64.exe` is **still the alpha.30 build** — locked by the
  running app, not rebuilt; only `bin_harness/` carries alpha.31.
- Stale `export` examples (upstream removed the keyword; names defined inside a
  `#Module` are exported implicitly, `#Import Export Name` re-exports an
  import): `examples/alpha21/02_module_basics.ahk`, `04_import_selective.ahk`,
  `05_lazy_module_init.ahk`, `06_module_file_scoping.ahk` (+ its
  `lib/StringUtils.ahk` / `lib/Collections.ahk`) exit 12 — `export Foo(x)` with
  a `{` block on the next line now parses as a call to `export`, so the body's
  `return` is "outside a function"; `examples/alpha22/05_export_function_call.ahk`
  loads with a warning and exits 10 ("This global variable has not been assigned
  a value. Specifically: export"); it ran clean (exit 0) on the alpha.30
  `bin/` engine. Logged as a CLAUDE.md open item; example files untouched.
- New this session (sibling agents): `docs/alpha/v2.1-alpha.31.md` (with a
  **Next** link added to `docs/alpha/v2.1-alpha.30.md` and its "latest release"
  blurb removed), `examples/Alpha31_Example.ahk`, `qa/tests/test_alpha31.ahk`
  (59 asserts, counted in the suite total above).
- Identity bump alpha.30 → alpha.31 in README.md, CLAUDE.md, updates.md,
  qa/README.md, debugger-tool/mcp-ahk/README.md, its `conformance_native.py`,
  and `tests/test_console_cli.py`. Historical "verified on alpha.30" statements,
  `@since` tags, `docs/alpha/*`, and existing `#Requires v2.1-alpha.30` lines
  left as-is (still satisfied by alpha.31).
- Review pass: the CLAUDE.md engine bullet and the mcp-ahk README requirement
  no longer claim `bin/` is alpha.31 (it is alpha.30 until rebuilt);
  updates.md `Eval` blurb and crash-log sample bumped alpha.29 → alpha.31
  (log line shape verified on the harness: `ahk=2.1-alpha.31+Console`).
- After restoring the parked console-review work on top of the five commits:
  harness rebuilt (`revision=d466022e-dirty`), full gate
  `tests/run_console_gate.py` **9/9 suites**, `qa: 645 passed, 0 failed,
  0 crashed across 10 file(s)` (`test_json_regressions.ahk` green again once
  its JSON code was back). `tests/test_console_cli.py` and
  `tests/test_powershell_cli.py` (committed in `7614a4f4`) now expect alpha.31.

### Session 6 (2026-09-10) — stale example repair for alpha.31

- Struct type strings: 14 files under `examples/` switched from `i32`/`u8`/…
  to the primitive classes (`Int32`, `UInt8`, `UInt16`, `UInt32`, `Int64`,
  `Float32`, `Float64`, `IntPtr`). Probed on the harness: **no `UInt64` or
  `UIntPtr` class exists**, so `u64` → `Int64` (bit-masking code in
  `alpha_tricks.ahk` still works under arithmetic shift) and `uptr` → `IntPtr`.
  `v2.1-alpha-features.ahk` also lost its bare `reserved: 32` field
  (alpha.30 removed untyped sizes) → `UInt8[32]`.
- `examples/struct_at_showcase.ahk` had a clobbered header since the alpha.29
  checkpoint (`afeedbeb`): the `Struct POINT` definition was missing and a
  stray `}` remained. Restored.
- `export` removal: keyword stripped from the alpha.21 module examples and
  libs; `05_export_function_call.ahk` rewritten to explain the alpha.22 →
  alpha.31 history. The examples had also used `#Import {X} from M` and bare
  `#Import "file.ahk"` expecting names to bind — both fail on this engine
  ("Invalid import" / names unset). Rewritten as `#Import M {X}`,
  `#Import M {X as Y}`, `#Import "file.ahk" {*}`,
  `#Import "file.ahk:Mod" {Name}`. `lib/StringUtils.ahk` dropped its
  `#Module` line so it is a true default-module file.
- Struct prototypes are type `Prototype` on alpha.31 and do not inherit
  `Object` methods (`HasOwnProp`, `GetOwnPropDesc`…). `Alpha24_Example.ahk`
  now borrows `Object.Prototype.GetOwnPropDesc.Call(...)`; the descriptor's
  `Type` is the class object, printed via `.Prototype.__Class`.
- `Map.Get(key, unset)` throws for a missing key (explicit unset = omitted);
  `v2.1-alpha-features.ahk` now resolves `default ?? 0` first.
- Observed: a `#Module` nothing imports **does run**, before `__Main`, on
  alpha.31 — contradicts the alpha.21 lazy-init note. Logged as an open item.
- Observed: `/Headless` does not suppress `MsgBox`; headless runs of the
  MsgBox examples blocked on real dialogs. Verification switched to scratch
  copies with `MsgBox` → `Print`. Logged as an open item.
- Result: `check` passes for every file under `examples/` (0 failures) on the
  alpha.31 harness; all touched examples run to exit 0 (GUI-only ones via
  `check`).

### Session 7 (2026-09-11) — `bin/` engine rebuilt to alpha.31

- The only holder of the `bin/AutoHotkey64.exe` lock was this session's own
  `.mcp.json` server (`AutoHotkey64.exe mcp`, PID matched by command line),
  not `_.ahk`; stopped that one PID only.
- Built the canonical engine the CI way (CMake + Ninja, VS18 BuildTools,
  `-DAHK_OUTPUT_DIR=bin_review` in `build_console_review/`), which embeds the
  git revision. `--version`: `v2.1-alpha.31+Console revision=ef2047d49c32
  compiler=MSVC 195035719`. The msbuild `build_local.bat` route was tried
  first and produces `revision=unknown` (the vcxproj never defines
  `AHK_BUILD_REVISION`) — use the CMake route for `bin/`.
- Gate `tests/run_console_gate.py` 9/9 against `bin_review/` and again
  against the copied `bin/AutoHotkey64.exe`. Previous alpha.30 exe kept at
  `tests/tmp/AutoHotkey64.exe.bak` (gitignored scratch).


### Session 8 (2026-09-15) — `/Coverage=` LCOV, single-process test runner, CI shape

- **Engine:** `source/coverage.{h,cpp}` + `/Coverage=<path>` (`--coverage=`).
  Lines found = every `Line` in every module chain minus structural types
  (`BLOCK_BEGIN/END`, `ELSE`, `CATCH`, `FINALLY`, `CASE`, `END_MODULE`) and
  line 0; lines hit = counted next to `Debugger::PreExecLine` (ExecUntil top,
  `PerformLoopWhile` per iteration, `EvaluateLoopUntil`). Report rewritten
  open-write-flush-close from `Script::ExitApp`, the SEH filter and the console
  ctrl handler. `Script::LastModule()` accessor added (mLastModule is private).
  Verified on mingw harness and MSVC (`bin_review`): gate 11/11 green.
- **Runner:** `tests/Test.ahk` (`Test.Case`, `Assert.*`, `::error` annotations,
  JUnit via `AHK_TEST_JUNIT`) + `tests/run.ahk` (explicit `#Include` list with a
  completeness check) + `check/framework/json.test.ahk`. Registered in the gate.
- **qa:** `AHK_QA_COVERAGE_DIR` makes every child write its own `.lcov`;
  `tools/lcov_summary.py` merges → table, merged tracefile, shields badge JSON.
  Baseline for `qa/Assert.ahk` + `qa/Harness.ahk` + `tests/Test.ahk`: 64.2%.
- **CI:** `build.yml` gains `check` (vendored engine, `tools/check_all.py`,
  80/80 files parse after fixing one continuation-section bug in
  `debugger-tool/ahk-error-agent/include/error-to-stderr.ahk`), `test`
  (artifact engine, coverage, badge force-pushed to `badges` branch on alpha
  pushes) and tag-only published releases (`v*`) instead of per-push drafts.
- Not done: `bin/AutoHotkey64.exe` still lacks `/Coverage` (locked; rebuild via
  the `bin_review` route when convenient). No `#Coverage` directive by design.

### Session 9 (2026-09-16) — Inspect(), ProcessPipe, /Trace=json, native mcp check/run/test

- **Inspect(Value, Depth, MaxItems)** in `json.cpp` (shares JsonBuf/WriteQuoted):
  own values serialized, getters/setters/methods/typed fields listed by name
  (own + base chain, stopping at Object/Class/Any prototypes), Array items,
  Map and JSON.Object entries, Func signature, `truncated`/`circular` flags.
  Needed a new `Object::OwnFieldAt` (mFields is private). The BIF entry in
  `lib/functions.h` MUST be in sorted position: the table is binary-searched,
  and an out-of-order entry makes the function silently "undefined".
  REPL prints object results through it (depth 1, 50 items).
- **ProcessPipe** (`child_process.{h,cpp}` Win32 layer + `process_pipe.{h,cpp}`
  script class). Durability findings fixed during the adversarial pass:
  `EOF` is a CRT macro (property renamed `AtEOF`); 4 KB pipes + 5 ms polling
  made a 5 MB producer take 18 s (now 1 MB buffers, drain without sleeping);
  a plain WriteFile to stdin deadlocks against a child busy writing (now an
  overlapped named-pipe write that pumps stdout/stderr while pending, with
  `Send(text, timeout)` → TimeoutError). Verified: 2 MB each way concurrently,
  200 KB single line across chunk boundaries, 1 MB stderr flood during a
  stdout ReadLine, reentrant reads from a timer, 40 spawns without handle
  growth, kill-on-release. Child-side `File.AtEOF` is unreliable on pipes.
- **/Trace=json** — statement events with file/line/function/thread/text;
  JSON escaping done in-place with a bounded buffer.
- **mcp verb**: `check`, `run`, `test` tools spawn the engine via
  `RunChildCapture` (job-killed at `timeout_ms`), return exit code, both
  streams, and parsed schema-2 diagnostics. Probed with unicode/space paths,
  missing file (13 + diagnostic), bad cwd (-32603), 5 MB stdout, bad args.
- New qa suites: `test_inspect.ahk` (58), `test_processpipe.ahk`; Python:
  trace JSON cases, MCP tool cases.


### Session 10 (2026-09-22) — PR #31: console cleanup landed as five commits

- Committed the 2026-09-19 cleanup tree (engine, tests, debugger-tool, ci,
  docs) on `feat/console-cleanup-20260919` → PR #31 against `alpha`. Gate
  14/14 against the MSVC x64 (Ninja) build of the exact tree before pushing.
- **CI MSVC arm failed (RC2135)**: the manifest path reached rc.exe through
  `$<$<COMPILE_LANGUAGE:RC>:AHK_MANIFEST_PATH=…>`, which the Visual Studio
  generator (`-A x64`/`-A Win32`) evaluates to nothing, so rc.exe fell back to
  the MSBuild-only `temp\AutoHotkey.exe.manifest`. Local Ninja+MSVC builds
  never showed it, and a stale `temp/` manifest masked it on this machine.
  Fix: define `AHK_MANIFEST_PATH` target-wide (forward slashes, C++ ignores
  it) and add `OBJECT_DEPENDS` on the generated manifest. Reproduced with
  `-G "Visual Studio 18 2026" -A x64` (BuildTools-bundled CMake; the system
  CMake 4.0.3 predates that generator) with `temp/` renamed away: build
  green, `generated/AutoHotkey.exe.manifest` embedded.
- Local VS-generator gotcha: the WSL-inherited `%PATH%` breaks tool lookup
  inside MSBuild (`cscript.exe` "not recognized", ml64 exit 1). Use a minimal
  `set PATH=C:\WINDOWS\system32;C:\WINDOWS;C:\Program Files\Git\cmd` before
  `vcvarsall`.
- Copilot review on #31, all four applied: badge push moved to its own
  `badge` job so the `test` job token is read-only; `Coverage::AppendUtf8`
  converts by explicit length (no terminator written past `size()`);
  `JsonObject::~JsonObject` detaches storage before releasing values, like
  `ClearItems`; README no longer claims `/Headless` keeps script `MsgBox`
  dialogs from blocking.
- Home.vue was a 0-byte file in the working tree; restored from HEAD.
- #16 closed as superseded by the workflow in #31. #17 rebased onto the #31
  branch (its base until #31 merges): `DBGpClient` keeps the stdio transport
  model plus #31's lifecycle guarantees; the shared `DBGpFramer` gained an
  opt-in `divertRaw` mode so raw `Print()` bytes on a stdio pipe are captured
  instead of duplicating framing; `fake-ahk.sh` committed executable (the
  launcher tests failed with EACCES on Linux without it). Client suites 4/4,
  23/23 (+2 skipped), 3/3; CI green on both branches.
- Privacy sweep: 15 tracked files still carried the home-directory path or
  the old repo id (hooks, `.mcp.json`, test_repl.sh, examples, plan docs).
  Scripts now derive locations from their own path with `AHK_*` overrides;
  `.mcp.json` uses `./bin/AutoHotkey64.exe` (verified to answer `initialize`
  from the repo root); `.claude/settings.local.json` untracked and ignored.

### Session 11 (2026-10-06) — Claude Code agent setup audit and repair
- Audited the agent setup (hooks, SessionStart context, `.mcp.json`, local
  settings, `uia` skill, CLAUDE.md, `.vscode/`) with parallel fact-gatherers,
  per-area auditors and adversarial verifiers: 89 findings, all confirmed.
- Root causes: every hook parsed JSON with `python3`, which is the Microsoft
  Store stub on this host, so the post-edit syntax gate never ran; Git Bash
  rewrites a bare `/Diag=json` into a path, so even a working parser checked
  `C:\Program Files\Git\Diag=json` (exit 13). The SessionStart context taught
  alpha.30, a WSL path, hidden or legacy `ahk` tools, and "`/Headless`
  suppresses all dialogs". `.mcp.json` launched the stale GUI build
  `bin/AutoHotkey64.exe` (ef2047d4, pre-a551fcd4): 5 MCP tools, no
  check/run/test, no Inspect/ProcessPipe//Coverage.
- Hooks rebuilt on the contract read from the installed Claude Code 2.1.287
  binary (PostToolUse carries `tool_response`; exit 2 + stderr reaches
  Claude; context goes in `hookSpecificOutput`). They are bash-only (no
  python/jq), ASCII, and resolve the engine as `AHK_CUSTOM_EXE`, then
  `bin/AutoHotkey64Console.exe`, then `bin/AutoHotkey64.exe`. An exe without
  the fork's marker text is refused: stock AutoHotkey pops modal #Warn
  dialogs, because upstream `/ErrorStdOut` does not cover warnings.
  Registration moved to the committed `.claude/settings.json`;
  `.mcp.json` now starts `./bin/AutoHotkey64Console.exe mcp` (8 tools).
- `bash .claude/hooks/test-hooks.sh`: 147 passed, 0 failed, 0 skipped.
  SessionStart: 35 ASCII lines in ~0.4 s.
- Found outside this repo, not changed: the user-wide `ahk` server's
  `AHK_PATH` is stock alpha.32, so `AHK_Eval` and `uia_*` fail; its
  `capture_error` can never capture (`queueError` has no live caller);
  `--coverage=` into a missing directory writes nothing and exits 0. No
  build toolchain is installed on this machine, so no task was build-tested.

### Session 12 (2026-10-07) — DBGp guidance synced with the ahk-mcp capture fix
- The ahk-mcp capture fix makes the `ahk` server's `capture_error` and
  `evaluate` work; a running server loads it only after a restart. It is on
  ahk-mcp's local branch `fix/dbgp-capture-error` (not pushed or merged;
  `dist/` rebuilt), so a checkout elsewhere gets `master`, which lacks it.
  Driven in-process
  from that `dist/` against `bin/AutoHotkey64Console.exe` (43776299d43a-dirty)
  with `/Debug=localhost:9437 /Headless`:
  - `capture_error` before `start`: `not_listening` in 1 ms. `start` with
    `port:9437` bound 9437 (with no `port` it moves past the held 9000).
  - Without `run`, `capture_error` started a script paused at line 1 and
    returned its ZeroDivisionError (line 5) in 2 ms; the engine exited 10. A
    second call after that exit timed out (2016 ms): the run's error was
    already returned, so the call waits for the next launch.
  - A step that reached a throw answered `break (error: ...)`. `capture_error`
    returned the queued error in 2 ms and the script was still paused 1.5 s
    later (`engine_state` `break`) until `run` (exit 10).
  - At a breakpoint, `evaluate` read `a`, `obj.name`, `obj.list[2]`, `m["k"]`
    and `obj.list.Length` in 0-1 ms and rejected `a + b` at once; a
    `breakpoint_set` `condition` was rejected at once (DBGp error 3). ahk-mcp
    `master`'s client (bundled with esbuild) failed both with
    `Command timeout` after 10020 and 10000 ms; `context_get` worked.
  - `throw ValueError("named what", "Inner", "some extra")` inside `Inner()`:
    `line` 5 (`Error.Line`), `stack_trace[0]` line 9, captured once
    (`list_errors` count 0 after exit 10). A thrown string has `extra` but
    no `what` or `ahk_stack`.
  - A second script (`#SingleInstance Off`) launched while a `Sleep(5000)`
    script was attached: `capture_error` timed out with
    `waiting_connections:1` and a `note`; the next call returned the first
    script's `session_ended` `{stopped, ok}` with `waiting_connections:1`,
    and the next the second script's ValueError (session 2). A relaunch of
    the same script does not wait like this: see Session 13.
  - An error queued after `run` with nobody waiting came back first after a
    relaunch, which was started at once (exit 10 within 1.5 s). A script that
    ended while nobody waited was reported once, as `session_ended` after the
    0.5 s grace (501 ms); the call after that timed out.
- Engine bug (this fork only): the uncaught-error report (stderr text and
  `--diag=json`) names the line the throw ran, not `Error.Line`, when they
  differ. `source/error.cpp:1797` passes `TokenToString(t)` to `GetLine` as the
  file name, and `t` last held `Extra` (else `Message`), so the lookup fails
  and the throw line stays; it should pass `file`. Repro: the same throw with
  an OnError callback added above it (prints `Error.Line`, returns 0) printed
  `Error.Line=6`, and the report said `what_line.ahk (10) : ==> named what`
  (`"line":10` with `--diag=json`), exit 10. Upstream
  v2.1-alpha.31 and .32 look the line up by file index; the call came with
  d8217d1a (`_ScriptGetLines`, the linecontext merge). By reading only: when
  neither `Message` nor `Extra` is an own property, `t` is read uninitialized.
- `JSON.Array` keyword tags, run on the same engine: `Push`, `InsertAt`,
  `RemoveAt`, `Pop`, `Length` and `Clone` keep each remaining item's tag
  (`[true,null,false,1]` grown to 6 gave `[true,null,false,1,null,null]`), and
  assigning an element drops only its tag (`h[2] := 0` gave
  `[true,0,false,1]`). CLAUDE.md said a length change drops all tags.
- CLAUDE.md (DBGp Protocol, the `ahk` bullet, the JSON bullet), the three DBGp
  hooks, `test-hooks.sh` and the hooks README now say this. `capture_error`
  resumes a paused script only when nothing is queued; its timeout guidance
  names the "error already returned" cause, the port `start` or `status`
  reports, and adds notes for `waiting_connections` and
  `unconfirmed_reports`. `evaluate` and conditional breakpoints are described
  per build, with PostToolUse guidance when an older build times out.
- Corrections after review (same engine and `dist/`; the DBGp run on port 9447):
  - The docs said `/Headless` was needed or an uncaught error would open a
    modal error box. Not on the console engine: without `/Headless` or a
    debugger a divide by zero printed its report on stderr and exited 10 in
    77 ms (`SetErrorStdOut(nullptr)` at console start, `error.cpp:1165`). The
    real modal prompt is the debugger's: with no listener on the port,
    `Debugger.cpp:2725`/`2751` call `FatalError`, which shows a "Failed to
    connect to an active debugger client. Continue running the script
    without the debugger?" MessageBox, with or without `/Headless` (only
    `/Debug=stdio` prints it instead); a connection lost mid-run shows the
    same kind of box. `/Headless` under `/Debug` only turns prompts such as
    `#SingleInstance` into stderr text (a refused relaunch then exits 64;
    see Session 13). Read from source, not run, to keep a dialog off the
    desktop.
  - A `run` that answered `Status: stopped` (clean script, exit 0) made the
    next `capture_error` wait out its timeout (3001 ms, `reason:"timeout"`);
    without that `run`, `capture_error` returned `session_ended`
    `{stopped, ok}` in 1 ms. The docs said only "returns session_ended when
    the script ends first".
  - The hooks no longer name the branch; they test for `error_capture` in
    `status` and point at CLAUDE.md. The SessionStart DBGp section is three
    lines (896 bytes, from 2103), since the debug toolset is hidden by default
    and the DBGp hooks carry the details; `test-hooks.sh` caps it.
- `bash .claude/hooks/test-hooks.sh`: 170 passed, 0 failed, 0 skipped. Seven
  mutations that restore an old claim (on a scratch copy of the hooks) each
  fail 1 to 11 cases. SessionStart: 34 ASCII lines, 5231 bytes.

### Session 13 (2026-10-07) — relaunch semantics, BIF corrections, open engine bugs
- A relaunch does not wait behind an attached run of the same script.
  `#SingleInstance` (default `Prompt`, `globaldata.cpp:78`) is checked before
  the debugger connects (`AutoHotkey.cpp:234`, connect at `:637`); under
  `/Headless` it prints `Another instance is already running. Use
  #SingleInstance Force or /force.` and exits 64 (`AutoHotkey.cpp:556`).
  Driven from ahk-mcp's `dist/` (local branch `fix/dbgp-capture-error`)
  against `bin/AutoHotkey64Console.exe` (43776299d43a-dirty) with
  `/Debug=localhost:9611 /Headless` (9612 for the waiting cases):
  - The same script relaunched while its first run was paused at a throw
    after a step, or still running: exit 64 with that text, never connected,
    `status` `waiting_connections:0`. A `capture_error` sent then returned
    the old run's `session_ended` `{stopped, ok}` when it ended.
  - `run` on the paused run (it exited 10), `clear_errors`, then the same
    relaunch: it connected as session 2 and `capture_error` returned its
    ValueError.
  - A different script, or a second copy of a `#SingleInstance Off` script,
    launched while a `Sleep(6000)` script ran: `status` and a timeout showed
    `waiting_connections:1` with the `note`; the next call returned the first
    script's `session_ended` with `waiting_connections:1`, the next the
    second's.
  - `clear_errors` while a script ran, then the script ended: the next
    `capture_error` still returned `session_ended` (509 ms) and the one after
    timed out. A script that ended unobserved, then `clear_errors`:
    `capture_error` timed out (1521 ms). `clear_errors` drops queued errors
    and a remembered end, not the end of a run still going.
- CLAUDE.md (DBGp Protocol), the three DBGp hooks and the hooks README now say
  this: let the old run exit (`run`, or `stop` then `start`) before a
  relaunch; the timeout guidance names the refused relaunch;
  `waiting_connections` means another script (or a `#SingleInstance Off`
  copy) is waiting; `clear_errors` acts on a run only after it ended. The
  ahk-mcp fix is described as a local branch (not pushed or merged).
- CLAUDE.md BIF bullets, each rechecked on the same engine:
  - An `Eval` `SyntaxError` has own `Message`, `File` `_Eval`, `Line` 0,
    `Column` 0, and `What`/`Extra`/`Stack` throw `PropertyError`;
    `SyntaxError("m", "w", "ex")` has `What`, `Extra`, `File`, `Line`,
    `Stack` and no `Column`.
  - `JSON.Array` tags: `Push`, `InsertAt`, `RemoveAt`, `Pop`, `Length`,
    `Capacity` and `Clone` keep the remaining tags, new items have none
    (`Push(true)` emits `1`), and assigning (even `h[1] := h[1]`) or `Delete`
    drops that element's keyword.
  - `Check` on a source with a VarUnset warning on line 1 and a `Goto` to a
    missing label on line 3 gives `Ok=0` and one diagnostic, the line-1
    warning; a warning-only source gives `Ok=1` and no diagnostics; a
    nonzero exit with no record gets a synthetic `Check:` diagnostic
    (`console_check.cpp:264`, from source).
- CLAUDE.md Open items now lists the engine bugs found this session, one line
  each with its source location; none is fixed.
- `test-hooks.sh`: the SessionStart DBGp-section cap counted the engine path,
  printed twice, so the copied-engine case failed with a long `TMPDIR` (1250
  bytes). It now measures the fixed text only (841 bytes, cap 1000). New
  assertions cover the refused relaunch and `clear_errors` wording; restoring
  the old `msg_fixed` and PreToolUse text on a scratch copy fails 14 cases.
- `tests/crashlog_check.ahk`, `test_ahkmon.ahk` and `test_check_bif.ahk` usage
  comments name `bin\AutoHotkey64Console.exe`. All three pass `check`;
  `test_check_bif.ahk` passes on the console engine, and `crashlog_check.ahk`
  exits 0, 14 and 64 as its comment says.
- `bash .claude/hooks/test-hooks.sh`: 170 passed, 0 failed, 0 skipped with the
  default `TMPDIR` and with a long scratch `TMPDIR`. SessionStart: 34 ASCII
  lines, 5231 bytes, 0.3 s.

### Session 14 (2026-10-08) — alpha.33 re-verification
(The 2026-10-08 workflow asked for "Session 13"; that number is already the
2026-10-07 entry above, so this one is 14.)
- Engine: `bin/AutoHotkey64Console.exe` and `bin/AutoHotkey64.exe` both report
  `2.1-alpha.33+Console`, revision `f7712ec15171` (MSVC, CI branch
  `ci/alpha33`) with `inspect`, `processPipe` and `coverage`;
  `bin/*.alpha31.bak` hold the previous alpha.31 engines. A session `ahk-mcp`
  server started before the rebuild still reported `2.1-alpha.31+Console` in
  `server_status`.
- Totals on alpha.33: qa 764 passed, 0 failed, 0 crashed across 13 files
  (762 + 2 new pins); console gate 14/14 suites; `test-hooks.sh` 170 passed,
  0 failed, 0 skipped; `check fork.d.ahk` CHECK PASS (exit 0, the usual
  `=> void` warnings); every tracked `examples/` file passes `check` (47/47).
  `tools/check_all.py` gives 227/229 and exit 1: both failures are stale
  copies under the orphaned `.kilo/worktrees/vanilla-toad` worktree, none in
  the repo itself.
- `qa/tests/test_alpha31.ahk` section 11: upstream alpha.32 `40a82a67` makes
  `a := src` (src a virtual reference) copy `__Value`. The note now says so and
  two asserts pin `Integer` 42; the alpha.31 backup engine fails exactly those
  two (`expected: Integer actual: QaCell`).
- Docs: README badge, intro and Eval line, updates.md base version, Eval
  line and crash-log sample now name alpha.33; `fork.d.ahk` `@since` for
  `Inspect` and `ProcessPipe` restored to `2.1-alpha.31+Console` (both came in
  `a551fcd4`, which reported alpha.31). The v2.1 no-value mode is described as
  coming from a top-level `#Requires` in the module's own file (upstream
  `47eabd41`, `08beacf1`): probes give v2.0 mode for one in an `#Include` or a
  function, v2.1 for one at the top level or in an included file that declares
  its own `#Module`. CLAUDE.md drops the `launch_script` advice (legacy,
  unregistered adapter) for `mcp__ahk-mcp__run`/`test` plus stdin forms checked
  in both shells (`'Print("hi")' | & $engine *`; Git Bash needs `'*'`, and the
  old `/ErrorStdOut *` line exits 12 there). `docs/AHK_V2_WORKFLOW_TECHNICAL.md`
  sections 6-8, `docs/VSCODE_SETUP.md`, and the function-named references in
  `docs/AHK_CONSOLE_STDOUT_PROCESS.md` follow suit.
- Module init: every module runs at startup in reverse creation order
  (`script.cpp:1042`); a first reference only runs one early (`c0ab7108`,
  `var.cpp:1444`). Probes: `NeverUsed` body, then `Used`, then `__Main`;
  `Y body start`, `X body ran`, `Y reads XVal=1`, `__Main`. Upstream design,
  not a fork regression; `docs/alpha/v2.1-alpha.21.md` no longer calls it lazy.
- CLAUDE.md open items: every engine-bug entry rechecked on alpha.33 with
  current `file:line` (error.cpp moved +6: `:1784`, `:1803`); none fixed. New
  entries: the `source_outline`/`workspace_symbols` regex scan
  (`mcp_server.cpp:930`), `--help` omitting `/Debug` and the `--` aliases,
  and follow-ups outside this pass's scope (`test_alpha33.ahk`, hard-coded
  version pins, `check_all` walking `.kilo/`, upstream `.github` files,
  `.vscode/launch.json:54`).

### Session 15 (2026-10-08) — engine fixes via CI
- Five commits on `fix/engine-bugs`, merged into
  `feat/console-cleanup-20260919` at `4e9349b5`. No local C++ toolchain, so CI
  was the first compile of each:
  - `7b1a23b6` json: `JSON()` and subclass calls throw `TypeError`, the generic
    `(Object.Call)` paths `ValueError` "Invalid base.", and
    `JSON.True`/`False`/`Null` are getter-only. Test
    `qa/tests/test_json_class.ahk`.
  - `76973889` debugger: a lost DBGp connection is reported on stderr instead
    of the Yes/No prompt. Test `tests/test_debugger_fatal.py`, added to the
    console gate.
  - `ec684fd0` coverage: a missing report directory is created and a failed
    write prints one stderr line (a warning record under `/Diag=json`); the
    exit code is unchanged. Test `qa/tests/test_coverage_missing_dir.ahk`
    rewritten.
  - `47bc3fcb` check: `Check()` builds its diagnostic from the first error
    record. Test `qa/tests/test_check_severity.ahk`.
  - `f14d7427` debugger: no Abort/Retry/Ignore box on a refused connect; the
    notice names the client and goes through `PrintErrorStdOut`.
    `test_debugger_fatal.py` exits 77 without starting an engine that lacks
    the notice text; the gate counts that as a skip, or a failure under
    `CI=true`.
- CI (workflow_dispatch): run 37801628398 (head `47bc3fcb`) and run
  37807040408 (head `f14d7427`) both succeeded: build (x64), build (Win32),
  build-mingw, debugger-clients and test green, badge and release skipped,
  console gate 15/15 on all three compilers.
- `bin/` now holds run 37807040408's artifacts: the four `bin/` exes match the
  run's sha256 files, and `AutoHotkey64Console.exe --version` reports revision
  `f14d74270a2b`. The previous `f7712ec15171` engines and capabilities files
  are `bin/*.alpha33.bak`.
- Local results on the new engines (the lead's run, on the merge `4e9349b5`):
  console gate 15/15 on the x64 and x86 Console exes and `test-hooks.sh` 170
  passed. After this docs pass, the same engine gives qa 862 passed, 0 failed,
  0 crashed across 15 files and `test-hooks.sh` 171 passed (the merge's
  `test_alpha31.ahk` pins and a new hooks README check).
- Docs pass, rechecked on `bin/AutoHotkey64Console.exe` (`f14d74270a2b`):
  `test_json_class` 48, `test_coverage_missing_dir` 41 and
  `test_check_severity` 22 passed, `test_debugger_fatal.py` 3/3 OK, and
  `check fork.d.ahk` passes. Probes on ports bound and then closed (never
  9000) gave `Debugger error: Could not connect to localhost:PORT; continuing
  without the debugger.` with no flags, `/Headless` and `/ErrorStdOut=UTF-16`,
  byte-identical in `/StdErrFile`; an RST after the init packet gave
  `Connection to localhost:PORT lost; ...`, stdin EOF under `/Debug=stdio`
  `Connection to stdio lost; ...`, and `--diag=json` one warning record
  (`what` "Debugger", `extra` the client); `detach` printed nothing, and every
  run printed its output and exited 0. Construction-only probes show `File`,
  `Func`, `BoundFunc`, `Closure`, `Enumerator` and `RegExMatchInfo` still
  build a plain Object on their native prototype from `X()` and
  `(Object.Call)(X)` (no method called).
- Docs updated: CLAUDE.md (Running and testing, `Check()` and `JSON`
  bullets, DBGp section, open items: five fixed, new ones added, the
  debugger-prompt trade-off recorded), `fork.d.ahk`, `updates.md` §17 and new
  §22, README, `docs/TREE_SITTER.md`, `docs/AHK_V2_WORKFLOW_TECHNICAL.md`,
  `tests/run.ahk`, the coverage test header, `.vscode/launch.json`,
  `examples/alpha21/README.md` and the example 05 comments (a Print copy runs
  `NeverUsed`, `Formatter`, `Logger`, then `__Main`). The coverage note in
  Session 11 and the debugger-dialog note in Session 12 describe engines
  before these fixes.
- Still open (CLAUDE.md): two notices when the init packet cannot be sent;
  an out-of-memory `ReceiveCommand` reported as a lost connection; the
  hand-copied JSON escapers in `Debugger.cpp` and `coverage.cpp`; the latent
  factory bug in `File`/`Func`/`RegExMatchInfo` and kin; a test guard that
  cannot see a reverted connect break; `Check()` field extraction reading past
  its record; and the earlier engine items (`&Module.Var`, JSON `MaxDepth`
  and `AllowTopLevelScalar` positions, `WritePropertyData`, the `error.cpp`
  `GetLine` and uninitialized-token pair, report truncation, crash-log
  `Stack`, Eval's `SyntaxError` and scope, `--help`, the outline regex, a qa
  pin for module order, zero-byte `FileRead`). By design, no build shows a
  debugger prompt now, because `mErrorStdOut` defaults to true (a GUI session
  continues silently).

### Session 16 (2026-10-08) — test runs on a hidden desktop

- `tools/run_hidden.py` runs a command on a hidden Win32 desktop
  (`CreateDesktop`, `STARTUPINFO.lpDesktop`) that every child inherits, in a
  kill-on-close job, sharing the caller's stdio and exit code. It reports each
  visible, non-minimized window its processes open, with the window's text.
  Verified with a probe: `MsgBox(..., "T3")` opened there (reported, not shown)
  and returned `Timeout`; a blocking `MsgBox` was killed at `--timeout` (exit
  124); `SendInput` from there returns 0 with error 5. AutoHotkey minimizes its
  hidden main window when there is no foreground window (`source/script.cpp:641`),
  which is always the case on that desktop, so minimized windows are not reported.
- `BitBlt` from the screen fails there (error 6), so `test_alpha31.ahk`'s five
  `PixelSearch` output pins crashed the file. They now run only when
  `ScreenCopyError()` can make the same 1x1 copy, and print a `SKIP` line
  otherwise; `qa/run.ahk` echoes `SKIP` lines as it does `FAIL` lines.
- Results under `run_hidden.py`: console gate 15/15 on the x64 and x86 Console
  exes (qa 857 passed, 0 failed, 0 crashed, plus the `SKIP` line), `check_all`
  103/103, native conformance 60/60, `test-hooks.sh` 171 passed. Run directly,
  `test_alpha31.ahk` still gives 61 passed (the pins ran).

### Session 17 (2026-10-12) — upstream v2.1-alpha.35 merge

- Merged upstream tags `v2.1-alpha.34` and `v2.1-alpha.35` (12 commits after the
  previous base `47eabd41`) on `m1/upstream-alpha35`. Two conflicts, both in
  `Map`'s native API (`source/script_object.h`, `.cpp`): upstream dropped the
  `LPTSTR`-keyed `SetItem` overloads and added `ValidateKey` and `ResultToken`
  forms of `SetItem`/`SetItems`. Kept one `SetItem(LPTSTR, ExprTokenType&)`
  for `json.cpp` and the fork's named temporaries (GCC rejects binding
  `ExprTokenType(...)` to a non-const reference). `ahkversion.h` is
  `2.1-alpha.35+Console` / `2,1,0,35`; every `2.1-alpha.33+Console` tag in docs,
  tooling and tests was bumped.
- **Upstream bug found and fixed**: `Script::GetSearchPath`
  (`source/script_module.cpp`, new in `3a1291c6`) set its duplicate-check
  pointer before the directory existence check, so after the first missing
  entry (`Lib`, for any script with no `Lib` folder) every later entry was
  compared with itself and dropped: the user and standard libraries and all of
  `AhkLibPath` were ignored and `#Include <Name>` failed with "Script library
  not found." Fixed by assigning the pointer only for a kept entry;
  `docs/upstream/alpha35-searchpath-last-dir.md` is the report.
- New `qa/tests/test_alpha35.ahk` (29 asserts): `Map` Float keys and `Array`
  Float/empty indexes throw `TypeError` in v2.1 mode and are accepted (or
  `IndexError`) in v2.0 mode, `Enumerable: false` hides a property from
  `Props()` only, `DefineProp` descriptor validation, v2.1 `<A_B>` has no `A.ahk`
  fallback while v2.0 keeps it, `AhkLibPath` from a `%TEMP%` script (the bug
  above), and `Print()` / verbatim single-arg / Format form on this engine.
- Results on the MSVC x64 build (`out/msvc/x64`, also installed into `bin/` and
  `Documents\Design\Coding\AutoHotkey\bin` with the previous engines kept as
  `*.f14d7427.bak` / `*.36b223e2.bak`): console gate 17/17 suites, `check_all`
  104/104, `test_print.ahk` 9/9, `test_alpha35.ahk` 29/29. `Print` output for the
  seven-case spec script is byte-identical to the `f14d7427` engine, with no
  flags, `/Headless` and `/ErrorStdOut`. A project MCP server started before the
  swap still runs the old file (renamed `bin/AutoHotkey64Console.exe.inuse.f14d7427`);
  reconnect it (`/mcp`) and delete that file.
- The "missing `Print`" report that started the session was a stale
  misdiagnosis: every fork engine has `Print`; ahk-mcp's inspector had run
  stock `C:\Program Files\AutoHotkey\v2\AutoHotkey64.exe` (its `config.js`
  resolver falls back to Program Files when no `AHK_*` variable is set).
- CI (2026-10-13, `workflow_dispatch` on `feat/console-cleanup-20260919`): run
  38342988713 on `56f57edb` failed the Win32 and mingw regression gates (x64
  cancelled by fail-fast) while the qa suite passed 908/908 on both. Cause: the
  runner's `%TEMP%` is the 8.3 short name `C:\Users\RUNNER~1\...`, and
  `test_diag_json_deep_stack_record_is_complete` (`tests/test_runtime_regressions.py`)
  and `test_generates_bundled_plus_fork_idempotently` (`tests/test_vscode_matcher.py`)
  compared the raw tempdir with the long form the engine and `gen_syntaxes.py`
  print. Reproduced locally with `TEMP` pointed at a short-name directory; both
  fixtures now `resolve()` the path (`d001b0b1`). Run 38343502990 on `d001b0b1`
  passed all jobs: debugger-clients, build (x64), build (Win32), build-mingw and
  test; badge and release skipped as on any non-tag, non-`alpha` run.

### Session 18 (2026-10-21) — upstream v2.1-alpha.36 merge

- Merged upstream tag `v2.1-alpha.36` (`0b8e6fa3`, five commits after
  `3a1291c6`) on `m1/upstream-alpha36` (`cc41eaa8`): `ObjCreateWithDataPtr`
  (`7aa2e0ea`), invalid constructor calls such as `RegExMatchInfo()`
  (`65189b9c`), the `#Import` conflicting-local error (`0b8e6fa3`), the
  `AhkLibPath` fix (`abe3ff20`) and freeing `mSearchPath` after load
  (`ee7f3514`). One conflict, `Script::GetSearchPath`: upstream's `abe3ff20` is
  the fork's `57bb8dcc` fix, so upstream's line was taken.
  `ahkversion.h` is `2.1-alpha.36+Console` / `2,1,0,36`; every
  `2.1-alpha.35+Console` tag was bumped, and the stale `AhkVersionN 2,1,0,33`
  in `build_local.bat` and `.vscode/tasks.json` fixed.
- **Upstream bug found and fixed** (`a41db9a1`): `Object::CreateStructPtr`
  now constructs through `si.create`, so `ObjCreateWithDataPtr` can build a
  `Map`, `Array`, `Buffer`, `ProcessPipe` or `JSON.Object`, but it still wrote
  the pointer at `obj + 1` while `DataPtr()`/`SetDataPtr()` read it at
  `object_size`. `ObjGetDataPtr` returned garbage, the pointer overwrote the
  object's first field, and the heap was corrupted (exit 127 on the official
  `AutoHotkey_2.1-alpha.36.zip`, sha256 `300f9610...5550`; 0xC0000374 in the
  qa child). Fixed by starting the suffix at `object_size`;
  `docs/upstream/alpha36-createstructptr-offset.md` is the report.
- `65189b9c` closes the CLAUDE.md "latent factory bug" item: `RegExMatchInfo`,
  `File`, `Func`, `BoundFunc`, `Closure` and `Enumerator`, called directly or
  through `Object.Call`, throw `ValueError` "Invalid base." (alpha.35 returned
  a plain Object on the native prototype). Fork classes probed on both
  engines: `JSON()`, `(Object.Call)(JSON)`, `ProcessPipe`, `SyntaxError`,
  `JSONError`, `(Object.Call)(Error)` and script subclasses are unchanged.
  New side effect: `(Object.Call)(Struct)` returns a `Struct`.
  `ObjCreateWithDataPtr(ProcessPipe, 0)` and `(JSON, 0)` skip `__New` but are
  safe (an unstarted pipe reports "The process was not started.").
- New `qa/tests/test_alpha36.ahk` (44 asserts): `ObjCreateWithDataPtr` on
  struct and script classes (Address 0, <65536, `__New` skipped, `__Delete`
  called), the native-class data pointer (section 3, in a child), the six
  constructor calls, the `#Import` local/after/alias/parameter conflicts
  (alpha.35 silently shadowed them), and `AhkLibPath` after a missing
  directory. On the pre-fix build of `cc41eaa8` only the two section 3
  asserts fail (child exit 0xC0000374). `test_alpha35.ahk` now expects
  `A_AhkVersion` instead of a literal version.
- Results on the MSVC x64 build `a41db9a12322` (`out/msvc/x64`): console gate
  17/17 suites (qa 947/947 across 18 files), `check_all` 106/106,
  `.claude/hooks/test-hooks.sh` 171/171. Installed into `bin/` and
  `Documents\Design\Coding\AutoHotkey\bin`, previous engines kept as
  `*.56f57edb.bak`; `bin/AutoHotkey64Console.capabilities.json` regenerated;
  the leftover `bin/AutoHotkey64Console.exe.inuse.f14d7427` deleted. Project
  MCP servers started before the swap still run the alpha.35 file (now
  `bin/AutoHotkey64Console.56f57edb.bak`) until reconnected (`/mcp`).
- **Upstream regression left as is**: the same `CreateStructPtr` change tests
  `obj->IsOfType(Object::sStructPrototype)` before `SetBase`, so struct views
  never get `CannotOwnProps`: `Pt.At(ptr).foo := 1` and `Int32.At(ptr).foo := 1`
  now succeed (alpha.35 `56f57edb`: `PropertyError`); `Pt()` still throws.
  Same on the official zip, exit 0. Added to the upstream report and CLAUDE.md
  open items; not fixed, to keep the fork's diff from upstream small.
- Pushed `feat/console-cleanup-20260919` (`2710a696..83d013e8`). CI
  (`workflow_dispatch`; the push alone starts no run): run 39685156323 on
  `83d013e8` passed debugger-clients, build (Win32), build-mingw and test, and
  build (x64) after one rerun of the failed job; badge and release skipped.
  The first x64 attempt failed one case: `test_powershell_cli.py`
  `test_bare_command` timed out after 12 s (`tests/test_powershell_cli.py:57`)
  on the job's first `powershell.exe` launch, while its other nine cases and
  the same suite in the Win32 and mingw jobs passed; the rerun passed it. CI
  counts qa 952/952 against 947 locally: `test_alpha31.ahk`'s five PixelSearch
  pins skip on the `tools/run_hidden.py` desktop, which cannot copy the screen.
- Not done: sending the upstream report for `CreateStructPtr`, and the
  struct-view `CannotOwnProps` fix.

### Session 19 (2026-10-22) — alpha.36 follow-ups

- **Struct views reject own properties again** (`f24c23d1`, branch
  `m1/alpha36-followups`): `Object::CreateStructPtr` now tests
  `obj->IsOfType(Object::sStructPrototype)` after `SetBase` instead of
  before it. Probed on `a41db9a12322` and the new build: `Pt.At`, `Int32.At`,
  a `Pt.Ptr` `__Value` dereference, `ObjCreateWithDataPtr` on a struct (also
  Address 0), on `Int32` and on `Struct` accepted `.foo := 1` before and
  throw `PropertyError` after; `ObjCreateWithDataPtr` on `Map`, `Object` and a
  script class still accept it; `Pt()` threw throughout. Alpha.35
  (`56f57edb`) threw for `Pt.At`, `Int32.At` and the dereference. Moving the
  test was preferred over the report's earlier `aBase->IsDerivedFrom` form,
  which misses a view of `Struct` itself (`IsDerivedFrom` starts at the
  base's base); the report now gives the moved test.
- `qa/tests/test_alpha36.ahk` section 7 (7 asserts, 51 in the file): on
  `a41db9a1` its five struct asserts fail, on the new build all pass.
- `tests/test_powershell_cli.py` (`165d7384`): `setUpClass` starts each shell
  once with a 120-s limit, so the first Windows PowerShell 5.1 launch on a
  fresh runner (run 39685156323's 12-s timeout) is not charged to a case.
  Local run: 10/10 in 10 s.
- Results on the MSVC x64 build `165d73849eb0`: console gate 17/17 suites (qa
  954/954 across 18 files), `check_all` 106/106, `test-hooks.sh` 171/171.
  Installed into `bin/` and `Documents\Design\Coding\AutoHotkey\bin`,
  previous engines kept as `*.a41db9a1.bak`; capabilities JSON regenerated.
- Still open: sending `docs/upstream/alpha36-createstructptr-offset.md` (now
  both issues) upstream.

### Session 20 (2026-10-25) — upstream v2.1-alpha.37 merge

- Merged `upstream/alpha` `279247ee` (fifteen commits after `0b8e6fa3`; the
  `v2.1-alpha.37` tag was announced on the forum but not pushed, rechecked
  before the docs commit) on `m1/upstream-alpha37` (`6460921b`), branched
  from `alpha` after PR #32 landed: `unset` as a null `Str`/`*`/`P` DllCall
  pointer (`1fa8d1f1`), `Struct.Prototype.__New(fieldValues*)` (`176a9d1d`),
  `IsSet(a.b)` implying a final `?` (`42fb8260`), `Struct.At(ptr)` on
  `Struct` itself (`d99ace41`), numeric struct instances passed by value to
  DllCall (`91ab8b82`), array-subtype callback parameters (`c20d449d`),
  `a.b()` with `b => unset` throwing `UnsetError` (`2f4f3967`), `a.b[c]` on a
  method throwing (`77595540`), `NumGet`/`NumPut` rejecting a wrong type
  (`2cdf79a6`), `DllCall(IntPtr, obj)` throwing `TypeError` (`f74fd031`),
  the `#Import A {invalid}` assertion (`348ae41b`), a debugger line-group
  crash (`d4522806`) and the `a & b::AltTabMenu` hook crash from v2.0
  (`43e233e7`). No conflicts; `CreateStructPtr` untouched, so `a41db9a1` and
  `f24c23d1` survive (`test_alpha36.ahk` 51/51). `ahkversion.h` is
  `2.1-alpha.37+Console` / `2,1,0,37`; every `2.1-alpha.36+Console` tag
  bumped except the historical note in `test_alpha36.ahk`.
- Every forum item probed on the alpha.36 engine (`165d7384`) and the new
  build before being written as an assert: `qa/tests/test_alpha37.ahk`, 8
  sections, 26 asserts; the alpha.36 engine stops at line 19 ("Missing a
  required parameter."). Not pinned: the array-subtype callback, because an
  array class (`Int32[2]`) is reachable only as a field type and
  `ObjGetBase` on a field value gives a prototype that `CallbackCreate`
  rejects; the debugger and hook crashes.
- Copilot's three engine findings on PR #32, rechecked: alpha.37's
  `2cdf79a6` closes the `NumGet(buf, "")`/`NumPut({}, ...)` one (also
  present on alpha.35, so not an alpha.36 regression);
  `DllCall(..., Int32.Ptr, Any.Prototype)` still exits 11 on alpha.35, .36
  and .37 (`IsCArrayOf` null base); the x86 callback slot overflow stays
  unverified. The two open ones are CLAUDE.md open items now.
- **Five alpha.37 regressions found and fixed** (`a911f73d`): Copilot's
  review of PR #33 flagged them in the upstream commits; each was probed on
  the merge build (`6460921b` x64, CI `5d296fb2` x86) and alpha.36 first.
  `NumPut("Int", 1, "Bogus", 2, buf)` wrote 2 with the first pair's size
  (`ConvertNumGetType` no longer reset `num_size`); `C().b()` with a getter
  that throws gave `UnsetError` instead of the getter's `ValueError`
  (`CallProperty` checked the token before `result`); `CallbackCreate(f, ,
  [Derived, "Void"])` for a subclass with only inherited fields threw
  "Parameter #3 ... invalid" until an instance existed
  (`GetStructCallbackArgInfo` wanted `StructInfoInitialized`; now
  `GetStructInfo(true)`); on x86 `DllCall("kernel32\lstrlenW", "Int64*",
  unset, "Int")` threw "Parameter list too large." and `"Double*", unset`
  before other arguments returned 2147483647 instead of 0 (the unset branch
  kept the 64-bit type; now `DLLARGTYPE_INTPTR` with the flags union
  zeroed); the Win32 callback stub and `param_slot_count` counted an array
  parameter at its struct size (from source, excluded for `MdType::Array`).
  A Win32 engine was configured and built locally (`build_msvc_win32`,
  `out/msvc/Win32`) to confirm the x86 cases before and after; a struct
  passed by value to a Win32 callback still arrives intact.
  `test_alpha37.ahk` section 9 (6 asserts, 32 in the file) passes on the
  fixed x64 and Win32 builds and fails 3 on `6460921b`;
  `docs/upstream/alpha37-regressions.md` is the report.
- Results on the MSVC x64 build `6460921b7672`: console gate 17/17 suites
  (qa 954/954 across 18 files), `check_all` 106/106; CI run 40216066837
  (`workflow_dispatch` on the branch) passed every build, test and
  debugger-clients job. On the fixed build: gate 17/17 (qa 980/980 across
  19 files). Installed into `bin/` (the console exe was held open
  by the project MCP server, so it was renamed aside rather than overwritten)
  and `Documents\Design\Coding\AutoHotkey\bin`, previous engines kept as
  `*.165d7384.bak`; capabilities JSON regenerated.
- Earlier the same day: PR #32 (`feat/console-cleanup-20260919`, 122
  commits) merged into `alpha` as `7a19a1ce` after two fixes: relative
  `AHK_TEST_JUNIT`/`AHK_QA_JUNIT`/`AHK_QA_COVERAGE_DIR` paths now resolve
  against `A_InitialWorkingDir` in `tests/Test.ahk` and `qa/Harness.ahk`
  (they landed in `tests/` and `qa/`, so CI run 40201881909's artifact had
  no JUnit report), and a CI step fails the test job when either report is
  missing. Stale local branches `fix/release-workflow-permissions`,
  `feat/stdio-supervisor`, `upgrade-alpha19-console` and `ci/alpha33`
  deleted; `f7712ec1` kept reachable as the local tag `ci-alpha33-engine`.

### Session 21 (2026-11-12) — upstream v2.1-alpha.38 merge

- Merged the `v2.1-alpha.38` tag (`afde2333`, released 2026-11-07 per the
  upstream docs' ChangeLog; the forum thread returned 403 to a fetch) on
  `m1/upstream-alpha38` (`c47c4c8b`), branched from `alpha` at `e34add4a`:
  eighteen commits after `279247ee`. `upstream/alpha` is five commits past
  the tag (`42ddbabc`) and was left out.
- Conflicts were only in code the fork had patched. `Object::CreateStructPtr`:
  upstream's rewrite (`Create(aBase, si, ...)`, `StructInfo::DataSuffix`)
  writes the pointer after `object_size` and sets `CannotOwnProps` from the
  base class, covering `a41db9a1` and `f24c23d1`; taken. `CallProperty`
  (`1e55d515`) and `GetStructCallbackArgInfo` (`51547074`, now
  `CloseStructInfo()`) fix two of the five alpha.37 regressions from
  `a911f73d`; taken. `CallbackCreate`'s `param_slot_count` keeps the fork's
  `MdType::Array` exclusion with upstream's `StructSize()`.
- One semantic conflict surfaced at build time: `ee8080f8` changed
  `ClassFactoryDef` and `StructInfo::create(size_t)` to `ctor(void*)`, so
  `source/json.cpp`'s `NewJsonObject` did not compile. It now
  placement-constructs into the memory `Object::operator new` allocated.
- Every changelog item was probed on the alpha.37 engine (`a911f73d`) and
  the merge build before becoming an assert: `qa/tests/test_alpha38.ahk`,
  8 sections, 35 asserts, `A_PtrSize`-relative. The alpha.37 engine stops at
  section 1. Findings: `ObjCreateWithDataPtr(S, buf)` exited 11 on alpha.37
  (the Buffer was taken as the address). `ObjGetDataSize` on a Prototype
  returned the unpadded size before any instance existed (5 for
  `{Int32, Int8}`; 8 now). `DefineProp` accepted `Pack: 3` and new typed
  properties after the size was taken. The module fixes need a module whose
  body runs before the one it imports (modules run in reverse order of
  creation); the first probes did not hit that and showed no difference.
  `class Y extends X.Ptr` is still "Invalid base class."
- Not pinned: `1fcc195f` (a struct whose `__New` throws, returned from a
  callback, is reported cleanly on both engines) and the v2.0 AltTab
  `Hotkey On/Off` fix. `CallbackCreate(f, , [S, "Int"])` fails on both
  engines because the array form takes struct classes (`Int32`) or
  `"Void"`; not a regression.
- Three existing asserts changed with upstream: `test_alpha35.ahk` (an
  invalid `DefineProp` descriptor is the generic "Parameter #2 invalid."
  since `ad5cfae6`; `What` still names the method) and `test_alpha36.ahk`
  (`At(0)` and `ObjCreateWithDataPtr(S, 100)` are accepted since
  `2042a5e7`).
- Results on the MSVC x64 build `c47c4c8bb179`: console gate 17/17 suites,
  qa 1021/1021 across 20 files, `check_all` 113/113, `examples/alpha37/*.ahk`
  all exit 0. A local MSVC Win32 build of the same commit
  (`build_msvc_win32`): qa 1021/1021, including `test_alpha37.ahk` section
  9's x86 cases. `DllCall(..., Int32.Ptr, Any.Prototype)` still exits 11 on
  alpha.38 (`IsCArrayOf` open item).
- Installed into `bin/` and `Documents\Design\Coding\AutoHotkey\bin`, previous
  engines kept as `*.a911f73d.bak` (renamed aside, since the project MCP
  server may hold the console exe); `bin/AutoHotkey64Console.capabilities.json`
  regenerated. `docs/upstream/alpha36-createstructptr-offset.md` is marked
  resolved upstream; `docs/upstream/alpha37-regressions.md` leaves sections
  1, 4 and 5 to report.
- Pushed as PR #35. CI run 43271605576 on `5497c7c8` passed every build
  (MSVC x64 and Win32, mingw x64), test and debugger-clients job; release
  skipped, as on any non-tag run. No local mingw toolchain exists any more
  (`build_mingw_x64` points at a removed `D:\msys64`), so that job is the
  only GCC build of the `NewJsonObject` change.
- `examples/alpha38/` (five scripts and a README, on `docs/alpha38-examples`,
  as `examples/alpha37/` was) exit 0 on x64 and Win32; `check_all` 118/118.
- **Four alpha.38 regressions found and fixed** (`b2885254`). Copilot's review
  of PR #35 flagged five; each was probed on `c47c4c8b` and alpha.37 first.
  Self-containing structs (direct, mutual, `S[2]`, through the base, and a
  `DefineProp` one) were accepted and crashed when constructed (exit 127 or
  139). `CloseStructInfo` sets `StructInfoClosed` before the layout, so it
  now holds `StructKind::Invalid` until the layout is done, an array of an
  invalid item is invalid, and a struct closed while its base was closing
  returns early. `ComValue` as a field type exited 11 (null `aClass`). A
  `Class(Int32)` field read `""`: a subclass inherited `Number` with a Void
  native type, so it now reverts to `Struct`. `GetOwnPropDesc`'s
  offset-by-name search assumed definition order in a name-sorted array. The
  fifth (nested-function wildcard import) is upstream's `c727bdf0`,
  cherry-picked as `9a2cf75e`. Two probes were wrong because a variable
  `h` and a class `H` are the same name: `h := H()` replaced the class, which
  looked like a `GetOwnPropDesc` bug; the README for the examples records it.
  `test_alpha38.ahk` section 9 (11 asserts, 46 in the file): `c47c4c8b`
  fails 9. On `b2885254`: gate 17/17, qa 1032/1032 on x64 and Win32,
  `check_all` 113/113 (118/118 with the examples), all ten alpha.37/alpha.38
  examples exit 0. Installed into both `bin/` folders, replacing `c47c4c8b`
  (not kept as a `.bak`); `docs/upstream/alpha38-regressions.md` is the
  report.
- CI run 43275401437 on `6d24bfd1` passed every job. Copilot's second review
  (requested with `gh pr edit --add-reviewer @copilot`; it does not re-review
  a push on its own) marked the five findings resolved and raised two more,
  both reproduced and fixed in `e474e616`. A function importing `D` and then
  `B` read `D`'s `X` where `B` re-exports `C` (alpha.37: `C`), because
  `FindImportedVar` used the calling function's imports while searching `B`;
  it now does so only when `scope->mModule == this`. A struct extending an
  invalid one kept its own fields' size (4), so `CallbackCreate` accepted it;
  an invalid structure's size is 0 now. Section 9 is 13 asserts (48 in the
  file); gate 17/17, qa 1034/1034 on x64 and Win32, all ten examples exit 0.
  Both `bin/` folders hold `e474e616`.
- CI run 43277056470 on `5f5d15fb` passed every job. Copilot's third review
  had no open issues on changed code and one it had missed: `afde2333`
  leaves an array class open until first use, so
  `DefineProp(Int32[2].Prototype, "extra", {Type: Int32})` was accepted, the
  array closed at 12 bytes, and `a[2]` was written at offset 6 (stride
  `size / item_count`). Alpha.37 threw "Cannot add typed property.", and so
  does `07fa54d7`, which refuses a prototype whose kind is `Array`. A script
  subclass `Class(Int32[2])` accepts extra fields on alpha.37 and alpha.38
  alike (not a regression; left alone). Section 9 is 15 asserts (50 in the
  file); gate 17/17, qa 1036/1036 on x64 and Win32, all ten examples exit 0.
  Both `bin/` folders hold `07fa54d7`.
- CI run 43278657310 on `97c9ba80` passed every job. Copilot's fourth review
  reported no open issues but a failed reviewer session, so a fifth was
  requested. It found `GetNumGetArgInfo` reading `GetStructInfo()`, which
  answers with the base's numeric type while a class is open: `NumGet(buf,
  Class(Int32))` read an Int32 until the class closed, then threw. Alpha.37
  accepted it until the class was instantiated. `e13b80d8` uses
  `CloseStructInfo()`, as `GetStructArgInfo` does, so a numeric subclass is
  always rejected. Section 9 is 17 asserts (52 in the file); gate 17/17, qa
  1038/1038 on x64 and Win32, all ten examples exit 0. Both `bin/` folders
  hold `e13b80d8`.
- CI run 43281421940 on `54b92412` passed every job. A sixth Copilot review
  did not run ("insufficient remaining quota"). PR #35 merged into `alpha`
  as `ec6f5b32` (`--merge`). `examples/alpha38/` followed on
  `docs/alpha38-examples`, rebased onto it, as `examples/alpha37/` did in
  PR #34.
- Upstream reports filed 2026-11-12 as GitHub issues on
  `AutoHotkey/AutoHotkey`, where #370 (another reporter's source-level alpha
  bug) was answered and fixed within three days; the issue template's forum
  link is for documented functionality. One issue per defect: #371-#377 for
  `docs/upstream/alpha38-regressions.md` sections 1-4 and 6-8, #378 and #379
  for `alpha37-regressions.md` sections 1 and 4 (section 5 as a from-source
  note in #379). Each repro was run first on the official alpha.38 and
  alpha.37 zips (alpha.36 too for the alpha.37 items), x64 and x86, through
  `tools/run_hidden.py`; every item reproduces. Section 1's crash code
  varies between runs (`0xC0000409`, `0xC0000005`, `0xC0000374`, or a
  Critical Error dialog). Official alpha.37 printed `Offset 0` for both
  fields of section 4's repro; alpha.36 refused an unset `"Int64*"`, so
  alpha.37 section 4 is a bug in the new feature, not a regression.
  `CallbackCreate` still refuses every array type (`Int32[2]`,
  `Class(Int32[2])`, `Int32[2].Ptr`), so alpha.37 section 5 stays
  unreachable from script. Not filed (not asked): the `IsCArrayOf` null
  dereference and `docs/upstream/alpha33-module-ref-addref.md`.
- Two older upstream bugs, filed on request. The alpha.34 `IsCArrayOf`
  crash (`DllCall(..., Int32.Ptr, Any.Prototype)`, and `Any.Prototype`
  assigned to an `Int32.Ptr` field: exit 11) is fixed in `a6763d81` with a
  null-base guard. Both cases now throw `TypeError` as on official alpha.33,
  and an `Int32[3]` still decays. `test_alpha38.ahk` section 10 pins it (54
  asserts in the file; `e13b80d8` fails it). Gate 17/17, qa 1040/1040 on
  x64, qa 1040/1040 on Win32, check_all 118/118. It crashes on the official
  alpha.34, 36, 37 and 38 zips (the alpha.35 zip was locked after download,
  probably by antivirus). Filed as AutoHotkey/AutoHotkey #380
  (`docs/upstream/alpha34-iscarrayof-null-base.md`). The alpha.33
  `&Module.Var` report (fixed here since `398dd37f`) still reproduces on the
  official alpha.38 zip, x64 and x86, and is filed as #381. There, one
  script-side `ObjAddRef(ObjPtr(ref))` no longer hides the crash once
  `Bump(&Mod.X)` runs, and the report says so. Both `bin/` folders hold
  `a6763d81`; `bin/AutoHotkey64Console.capabilities.json` was regenerated.

### Session 22 (2026-11-15) — upstream `alpha` after the alpha.38 tag

- The `upstream` remote's push URL is now `DISABLED` (fetch still works), so
  nothing from this clone can be pushed to `AutoHotkey/AutoHotkey`. The
  issues #371-#381 filed there on 2026-11-12 were filed by mistake: the
  maintainer wanted the fork updated, not upstream. Lexikos closed and fixed
  all eleven on 2026-11-13.
- Merged `upstream/alpha` (`768d9bdc`, 18 commits past `42ddbabc`) on
  `m1/upstream-alpha38-post` as `ca5b713b`. Upstream's fixes for #371-#381
  are the fork's own commits, applied unchanged with TrueCrimeDev as author,
  so `script_object.cpp`, `script_module.cpp`, `CCallback.cpp` and
  `DllCall.cpp` merged with no difference. Also in: breakpoints in
  `#Module`s (`7db739be`), the v2.0 merge (`property_value` corruption,
  `source`-command and disconnect hangs, RegEx invalid UTF-16 crash,
  `Format` overflows) and the Gui DPI font fix. Conflicts: `Debugger.cpp`
  kept the fork's side (its transports already treat a 0-byte read as a
  disconnect); `interop.cpp` took upstream's rewrite of the #377 `NumGet`
  fix (an unclosed layout is rejected instead of closed).
- `1c1994e1` unlinks every function body from its module's line list.
  `Script::GetLine` and coverage walked only those lists, so
  `_ScriptGetLines` inside a function returned nothing, an uncaught error
  made inside a function was reported at the throw line again, and
  `/Coverage` lost every line inside a function (the two coverage tests
  failed; the first two were found by probing). `ec2f18d9` walks each
  function body too; two new `tests/test_runtime_regressions.py` cases pin
  them. A `_ScriptGetLines` range inside a function now stops at its
  braces, and one outside a function skips over the body.
- On `ec2f18d9`: gate 17/17 and qa 1040/1040 on x64, `check_all` 118/118;
  Win32 qa 1040/1040 and the runtime-regression and coverage suites pass.
  `bin/AutoHotkey64*.exe` hold `ec2f18d9` (sha256 `53e6a8e75edeec0f` GUI,
  `7c84d6797927d2e6` Console); the previous pair is `bin/*.a6763d81.bak`.
- Corrections to the two bullets above: the merge brought in all 23
  commits after the alpha.38 tag (merge base `afde2333`, with `c727bdf0`
  already cherry-picked), not 18 after `42ddbabc`; and the line-list split
  is `1c1994e1` (`7db739be` is its breakpoint follow-up). The commit
  messages of `ca5b713b` and `ec2f18d9` keep the old wording.
- Upstream tagged `v2.1-alpha.39` on `768d9bdc` (2026-11-14), the commit
  merged above, so the fork already had alpha.39's code. `560b1f7e` moves the
  version string to `2.1-alpha.39+Console` (`source/ahkversion.h`,
  `build_local.bat`, VS Code tasks and generator, `fork.d.ahk`, README,
  BUILD, updates and two tool docs) and adds `qa/tests/test_alpha39.ahk`
  (5 asserts: function definition expressions under `if`/`else`, the #370
  link fix and the range boundaries through `_ScriptGetLines`, a line inside
  a function found by number, `WinGetTransparent` returning `""`). Four of the
  five fail on `a6763d81` (run from a copy with `#Requires` lowered); the
  fifth pins `ec2f18d9`. Release note: `docs/alpha/v2.1-alpha.39.md`.
- On `560b1f7e`: gate 17/17 and qa 1045/1045 on x64, `check_all` 119/119,
  Win32 qa 1045/1045. `bin/AutoHotkey64*.exe` hold `560b1f7e` (sha256
  `ac8926b45b62ab60` GUI, `382833c77f55bb1d` Console);
  `bin/AutoHotkey64Console.capabilities.json` was regenerated.

### Session 23 (2026-11-16) — open items and housekeeping

- Re-ran three open items on `560b1f7e`: an empty `FileRead` under a v2.1
  `#Requires` threw `UnsetError`, and `JSON.ParseAt` with
  `AllowTopLevelScalar: false` reported `(line 1, col 1, pos 1)` and left
  `Pos` where it was. Both still reproduced.
- `be8ecff3` fixes them, and the outline matcher. `FileRead` sets an
  explicit `""`. The JSON scanner records where the top-level value starts,
  so `Parse`, `Validate` and `ParseAt` report a rejected scalar there, and
  `ParseAt` moves `Pos` past it. The new `ParseAt` assert then showed every
  `ParseAt` error counting its line from `Pos` but its column from the start
  of `Text` (`line 1, col 6` for a scalar on line 2); `ThrowParseAtError`
  recounts both from the start of `Text`, only on failure. `MatchFuncDecl`
  balances parentheses, skips quoted strings and accepts `=>`, and
  `mcp.ahk`'s `_FuncDeclRe` matches the same lines.
- New asserts: `qa/tests/test_fileread_empty.ahk` (3, the v2.1 case fails on
  `560b1f7e`) and four in `test_json.ahk` (all fail on `560b1f7e`).
  `conformance_native.py`'s fixture gained a function with a parenthesised
  default and a fat-arrow function: 60/60, and the old engine fails the two
  outline diffs. `source_outline` on `qa/Harness.ahk` now finds `RunQaChild`
  and `SnippetOut`.
- Verified on the installed `be8ecff3` engines: gate 17/17, qa 1052/1052
  across 22 files on x64 and on Win32, `check_all` 120/120.
- All four `bin/AutoHotkey{64,32}{,Console}.exe` are now the local MSVC build
  of `be8ecff3` (sha256 `d6655f048e5ed14b` x64 GUI, `d23738e2082d5d3c` x64
  Console, `f7adeef9043f87fd` Win32 GUI, `05536a6485721630` Win32 Console);
  the 32-bit pair had still been alpha.33 (`f14d7427`). Both capabilities
  JSON files were regenerated. Backups pruned from 23 files (35 MB) to the
  x64 pairs `*.560b1f7e.bak` and `*.a6763d81.bak`.
- Housekeeping: the upstream issues the fork filed by mistake (#371-#381)
  were all closed by alpha.39 (`cddd24af`, `37252fd8`, `ab46ff0e`,
  `3e817b79`, `c8e6cd51`, `5378e6da`, `776836e3`). In the files they touch
  (`script_object.cpp`, `interop.cpp`, `DllCall.cpp`, `CCallback.cpp`) the
  fork now differs from the tag only in mingw compatibility (named
  `ExprTokenType` temporaries, `std::min`) and its own features
  (`ProcessPipe`, `JSON`, the `JSON.Array` tag hooks). Each
  `docs/upstream/` report says so. `CLAUDE.md`'s Current State is cut to a
  summary that points here, and its "report it upstream" to-dos are gone.
  `.github/FUNDING.yml` is deleted, and the issue template config enables
  blank issues and keeps the forum links for script help and stock-AutoHotkey
  bugs only.

### Session 24 (2026-11-16) — `/Headless` dialogs, DBGp `eval`, small fixes

- `ac51392e`: under `/Headless` (and `check`/`test`) `MsgBox`, `InputBox`,
  `FileSelect` and `DirSelect` no longer open. Each answers as Enter would
  (default button; OK with the default text; Cancel for the file dialogs) and
  `Script::ReportHeadlessDialog` reports it on stderr, as text or a
  `"kind":"dialog"` record under `/Diag=json`. Two
  `test_runtime_regressions.py` cases; `be8ecff3` blocks on the first
  `MsgBox` until the 10 s timeout. `Gui` is unchanged.
- `4491441f`: DBGp `eval` through `ConsoleEval::Evaluate` in the paused
  function's scope; one `<property>`, or error 206 with the exception's
  message (`EXCPTMODE_CATCH` keeps the thrown token, which
  `EXCPTMODE_DEBUGGER` alone would free unreported). New
  `tests/test_debugger_eval.py` (5 cases, all failing on `be8ecff3`) joins the
  gate, which is now 18 suites.
- `cafc3c72`: JSON `MaxDepth` counts containers in the parser as the writer
  does; the stdio transport notices a failed flush, so `/Debug=stdio` with no
  reader on stdout runs the script instead of waiting on stdin, and
  `Connect()` reports that once; the crash log indents stack lines with LF.
  Probing the double notice showed it could not happen over stdio until the
  flush check, so the new `test_debugger_fatal.py` case holds stdin open: the
  old engine never runs the script.
- `4e7cc003`: `test_alpha33.ahk` sections 4-9 (Struct `DefineProp`/
  `ObjSetCapacity` TypeError, unset getter indexed, `NumPut`/`NumGet` with
  `Int32`, `#Import` in a function, `#Requires` in an `#Include`, module
  start-up order). The `#Requires` probe showed an included file's
  `#Requires` still sets the mode for that file's own code (its function
  threw `UnsetError` while the main file's same call returned `""`); the
  `CLAUDE.md` note calling it inert is corrected.
- `7d6bc796`: `--capabilities` features list `headlessDialogs` and
  `dbgpEval`; `--help` and the SessionStart context describe `/Headless`.
- On `7d6bc796`: gate 18/18 on x64 and on Win32 (qa 1064/1064 across 22
  files on each), `check_all` 120/120, `conformance_native.py` 60/60, hook
  tests 171/171. All four `bin/AutoHotkey{64,32}{,Console}.exe` hold
  `7d6bc796` (sha256 `65a317ec18dd5b6c` x64 GUI, `5c9a9eaad02712ce` x64
  Console, `42caf0f1259a83a3` Win32 GUI, `5e8a37e77f4ab1a3` Win32 Console);
  the previous x64 pair is `bin/*.be8ecff3.bak`.

### Session 25 (2026-12-07) — upstream v2.1-alpha.40 merge

- Merged the `v2.1-alpha.40` tag (`9d0f7605`, released 2026-12-06 per the
  upstream docs' ChangeLog) on `m1/upstream-alpha40` as `80957d1e`, branched
  from `alpha` at `48212642`: 43 commits after `768d9bdc`, including the
  v2.0.32 and v2.0.33 merges. `upstream/alpha` is at the tag. Not pushed.
- Left out: `packaging/`, the `help` and `packaging/content/UX` submodules,
  `.gitmodules` and `.github/workflows/packaging.yml` (it triggers on `v*`
  tags, which this fork pushes, and checks the submodules out over SSH), and
  the issue-template change. The `.sln`/`.vcxproj` changes (dynamic UCRT,
  `Release(installer)`, `ws2_32`) came in; CMake needed none (it already
  links `ws2_32`, defines no `NO_*` switch and keeps the static CRT).
- Conflicts: `error.cpp` keeps the fork's `GetLine` call in `ShowError`
  (upstream's `fc33ad17` uses `FindFirstLineForErrorBox` under
  `CONFIG_DEBUGGER`; the fork's already walks function bodies);
  `Debugger.cpp` takes upstream's removal of `wspiapi.h`; `config.h`,
  `functions.h`, `script_object.cpp` and `stdafx.h` keep both sides.
- `2ac6bb1f` changes `x64stub.asm` (xmm0-3 saved below the return address,
  `rax` copied to `xmm0`, 8*9 frame) and `RegisterCallbackCStub` reads
  `params[-2..-5]`. The mingw build assembles the fork's own
  `x64stub.s`, which the merge did not touch and which would have left the
  C stub reading garbage; ported by hand in the merge commit. No local mingw
  toolchain, so CI is its first build.
- Each changelog item was probed on `7d6bc796` and the merge build. No
  difference through the fork's stderr report for the re-throw line
  (`fc33ad17`) or the function-name brace (`55d6c753`); the latter shows in
  `_ScriptGetLines` text (`Outer(…) {`). Float callbacks showed no
  difference through `DllCall`, which mirrors float arguments in the integer
  registers; a machine-code thunk that loads only xmm0/xmm1 gives 0.0 on
  alpha.39 and the right values on alpha.40. The module fix needs the
  importing module to run first (created last). On alpha.39 the RegEx
  regression also rejected U+FBFF, not only U+FC00..U+FFFF.
- **Upstream bug found and fixed** (`d5a83a86`): `Hotstring("RndChars")`
  returned normally and its "Invalid option." error surfaced on a later
  line, because `3bcf273d` returns `FAIL` (0) from an `FResult` function.
  `FR_FAIL` now.
- `adb06055`: version string to `2.1-alpha.40+Console` in the same files as
  `560b1f7e`, and `qa/tests/test_alpha40.ahk` (6 sections, 8 asserts, 7 on
  Win32). Seven fail on `7d6bc796` (run from a copy with `#Requires`
  lowered). Not pinned: breakpoints on default initializers, `#SuspendExempt`
  in an import, the hotstring `S` option, `A_IsAdmin`, `#Include *resource`.
- `Hotstring("NoMouse")` (function form) now throws; only `#Hotstring
  NoMouse` is valid. A line starting with `!t ? ...` after a ternary line is
  a syntax error on both engines (taken as a continuation); not new.
- On `adb06055`: gate 18/18 on x64 and Win32 (qa 1072/1072 and 1071/1071
  across 23 files), `check_all` 121/121, `conformance_native.py` 60/60, hook
  tests 171/171. All four `bin/AutoHotkey{64,32}{,Console}.exe` hold
  `adb06055` (sha256 `804e68e0b6fb843d` x64 GUI, `755dff3543946f13` x64
  Console, `1ebe2d2116aa9f01` Win32 GUI, `99802a25af8c608a` Win32 Console);
  the previous x64 pair is `bin/*.7d6bc796.bak`, and both capabilities JSON
  files were regenerated. `Documents\Design\Coding\AutoHotkey\bin` was not
  touched.
- Pushed as PR #43. CI run 47909340196 on `74541508` passed every build
  (MSVC x64 and Win32, mingw x64, the first build of the `x64stub.s` port),
  test and debugger-clients job; release and badge skipped, as on any
  non-tag run.

### Session 26 (2026-12-21) — upstream v2.1-alpha.41 merge

- Merged the `v2.1-alpha.41` tag (`6b94344c`, released 2026-12-20) on
  `m1/upstream-alpha41` as `8e595dea`, branched from `alpha` at `61e6223f`
  in a separate worktree (`AutoHotkey-wt-alpha41`): 16 commits after
  alpha.40, including the v2.0.34 merge and v2.0.35's four fixes. PR #47.
- Left out: the `help` and `packaging/content/UX` submodule bumps and
  upstream's README changes. No new source file and nothing under
  `source/libx64call`, so CMake and `x64stub.s` are unchanged.
- Conflicts: `hotkey.cpp` keeps `FR_FAIL` in `BIF_Hotstring` (`d5a83a86`;
  upstream still returns `FAIL`) with upstream's
  `ParseOptions(name, Defaults().HS)`; `script.h` keeps both sides.
- Upstream replaced `ScriptModule::mPrev` with `mNext` from
  `mFirstModule`. `Script::GetLine` (`error.cpp`) and coverage's line
  collection walk it forward; `LastModule()` became `FirstModule()`.
- Probed each changelog item on `61e6223f` (`bin/`) and the merge build.
  Startup order went from `Gamma, Beta, Alpha, main` to
  `main, Alpha, Beta, Gamma`; an `#Import` runs the imported module before
  the importer; `*Lazy` and `*NoRun` are "Invalid import" on alpha.40; a
  sub-module's `DetectHiddenWindows`/`SetTitleMatchMode` no longer reach
  `__Main`; `Mod(-0x8000000000000000, -1)` is 0 (was exit 11, 0xC0000095);
  `FileGetSize`/`FileGetTime` throw `ValueError` on a wildcard. A file
  opened with `w-rwd` already reported `FileExist`/`FileGetAttrib` "A" on
  alpha.40, so the locked-file fixes are not pinned.
- `qa/tests/test_alpha41.ahk` (8 sections, 10 asserts; 9 fail on
  `61e6223f` from a copy with `#Requires` lowered). `test_alpha33.ahk`
  section 9 and `test_alpha40.ahk` section 2 pinned the old order and were
  the gate's only two failures on the merge build (17/18, qa 1072 passed
  and 2 failed); section 9 has the new order and section 2 imports with
  `*Lazy` so the reference still runs the module.
- A sub-module body now runs in its own thread after `__Main`. Probed on
  both engines: an uncaught error there exits 10 at its own line (`run`,
  `test`, `--diag=json`), `ExitApp(3)` exits 3, and `--coverage=` records
  every sub-module line. No difference but `main` printing first.
- Final, MSVC x64: gate 18/18, qa 1084/1084 across 24 files, `check_all`
  122/122. Win32 (built from `45e56917`): gate 18/18, qa 1083/1083. Hook
  tests 171/171 on the new `bin/`. Not run: mingw, `conformance_native.py`.
- All four `bin/` engines replaced with these builds; the alpha.40 four are
  `bin/*.61e6223f.bak`.
- `c8bc9f83`: the exe's numeric file version (`AHK_VERSION_N`) still said
  2.1.0.38, as it had since the alpha.38 bump, because the later bumps
  changed only the version string. It is 2.1.0.41 now. Rebuilt x64 and Win32
  from it (gate 18/18 on both, qa 1084/1084 and 1083/1083) and put those
  four in `bin/`.
- Version string to `2.1-alpha.41+Console` in the same files as `adb06055`;
  `docs/alpha/v2.1-alpha.41.md` added, and the alpha.21 note and example
  say that alpha.41 changed the order they describe.
- Built MSVC x64 only (VS 2022 Build Tools 14.44, CMake/Ninja) into the
  worktree's `out/msvc/x64/`. `bin/` not touched; Win32 and mingw not
  built.

### Session 27 (2026-12-21) — engine speed and build changes

- `m1/build-and-runtime-speed`, on top of the alpha.41 merge and PR #45,
  commits the work that had been uncommitted in the main checkout since
  2026-12-12 and adds the build fixes below. Left uncommitted there: the draft
  `docs/plans/2026-11-17-lean-console-core.md` and a personal
  `tools/AutoHotkey.code-workspace`.
- **Bug found while reviewing it**: compiling a pattern on its second use made
  `(a|b)*c` on 1,500 characters match once and then throw `Error` -27
  (`PCRE_ERROR_JIT_STACKLIMIT`), because JIT code has a 32 KB stack.
  `RegExExec` retries such a match in the interpreter, and patterns with
  callouts are no longer compiled, so a retry cannot call the script twice.
  Pinned by `qa/tests/test_regex_jit.ahk` (8 of 15 asserts fail without it).
- The other engine changes were compared with the alpha.41 engine on 360
  generated scripts (string, array and JSON operations; 127,000 output lines)
  and on the LCOV reports of five suites. No differences.
- **`MdFunc.cpp` was 12 of the 13 seconds of a full build**: `EVAL` in
  `source/map.h` rescanned each of the BIF table's argument lists 2,187 times.
  `EVAL4` gives byte-identical objects (x64 and Win32, both MSVC
  preprocessors).
- **LTO** (`AHK_LTO`) is an option now, off by default. As first written it was
  always on, which made local builds slower than before: 18.7 s full and 9.4 s
  after one edit, against 13.4 s and 1.9 s on `alpha` and 5.6 s and 0.9 s now
  (24 threads). It gains about 3% at run time. On four cores, as in CI, a full
  build went from 43.5 s to 21 s without LTO and 28 s with it.
- **Revision**: an engine built from edited, unstaged source reported a clean
  commit. `cmake/BuildRevision.cmake` runs on every build instead of at
  configure time; `tests/test_ci_tools.py` covers it.
- **Stack**: links reserve 4 MB. Script recursion reaches about 1,390 frames
  instead of 340.
- Measured and not done: delay-loading eleven system DLLs saves 2 ms of a
  30 ms start.
- Verified: gate 18/18 on x64 with and without LTO and on Win32 (qa 1452/1452,
  1452/1452 and 1451/1451 across 25 files), `check_all` 124/124,
  `conformance_native.py` 60/60, and the TypeScript client tests.

### Session 28 (2026-12-21) — PR #46 brought up to date

- Merged `m1/build-and-runtime-speed` into `fix/alpha40-console-correctness`
  as `722d5674`. Both branches had rewritten `ProcessPipe`'s line buffering;
  PR #46's version stays, because it also keeps embedded NULs. `ParseNumber`
  combines the direct integer parse with `StrictNumberRange`: 30,000 random
  number tokens give the same result as the alpha.41 engine.
- The version now has one definition, `AHK_VER_ALPHA` and its siblings in
  `source/ahkversion.h`. The string, the exe's file version and the tests
  derive from it, so a bump changes one number there plus the docs.
- Gate 18/18 on x64 with and without LTO and on Win32 (qa 1515/1515,
  1515/1515 and 1514/1514), `check_all` 125/125, `conformance_native.py`
  60/60.

### Session 29 (2026-12-21) — `check` for many files, `--strict`, `--timeout`, `-e`

- `m1/console-check-and-one-liners`, on top of PR #46. User reference:
  `updates.md` §30.
- **False pass fixed**: `check good.ahk broken.ahk` read only the first file and
  returned 0. The parser stopped at the first filename and handed the rest to
  `A_Args`, which nothing reads in check mode. `CheckPaths`
  (`source/console_check.cpp`) now checks every file, folder and wildcard, one
  child engine per file, up to 16 at once. One existing file still takes the
  old in-process path and prints the same verdict.
- `check --strict` returns 13 if anything was warned about
  (`Script::mWarningCount`, counted in `ScriptWarning`).
- `--timeout=SECONDS` for `run` and `test`: a thread reports the current line
  and ends the process with 124. It reads no call stack, because the script's
  thread is still changing it. 284 busy scripts stopped this way (string and
  object churn, exceptions, recursion, Eval, JSON, regex) all ended cleanly.
- `-e code` goes through the stdin-script path with a memory buffer, so stdin
  stays free for the script.
- `FormatDiagJson`'s record writer is now `DiagJsonRecord`, which
  `ReportFileError` and `ReportTimeout` share.
- The native MCP `check` tool drops `args`, which the command would now take
  for more files.
- `.claude/hooks/test-hooks.sh` failed one case in any checkout with CRLF line
  endings, because it matched wrapped text with only LF removed.
- Verified: gate 19/19 on x64 with and without LTO and on Win32 (the new suite
  is `tests/test_console_check.py`, 29 tests), `conformance_native.py` 60/60,
  hook tests 171/171.
- PRs #47, #45, #48, #46 and #49 each contain the ones before, so merging #49
  landed all five. `bin/` holds a local `-DAHK_LTO=ON` build of that merge.
