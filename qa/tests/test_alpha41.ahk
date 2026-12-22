#Requires AutoHotkey v2.1-alpha.41
; test_alpha41.ahk -- pins behaviour from upstream v2.1-alpha.41 (tag
; v2.1-alpha.41 = 6b94344c, released 2026-12-20), merged into the fork as
; 8e595dea. Every fact below was verified against 2.1-alpha.41+Console; the
; "OLD:" note on a section records what 2.1-alpha.40+Console (61e6223f) did,
; so an assert that only passes here is genuinely pinning the change. Nine
; of the ten asserts fail on 61e6223f (run from a copy with #Requires
; lowered); the reported line of a sub-module error passes there too.
;
; Not pinned: module-specific hotkey directives and #Hotstring options
; (48ddd3ba), which need keyboard input to observe, #StructPack across a
; reopened module (6e844d1a), and FileExist/FileGetAttrib on a locked file
; (6d4ec688, 8fecd121): a file opened here with no sharing already reported
; its attributes on alpha.40.
#Include ..\Assert.ahk
#Include ..\Harness.ahk

Lines(parts*) {
    out := ""
    for p in parts
        out .= p "`n"
    return out
}

; 1. __Main runs first; sub-modules nothing imports run after it, in order of
;    definition (116d32e1, e800b22a). An #Import between sub-modules that are
;    already in that order changes nothing.
; OLD (alpha.40): reverse order of creation with __Main last:
;      "Gamma, Beta, Alpha, main".
r := RunSnippet(Lines(
    "Print('main')",
    "#Module Alpha",
    "Print('Alpha')",
    "#Module Beta",
    "Print('Beta')",
    "#Module Gamma",
    "#Import Alpha",
    "Print('Gamma')"))
Assert.eq(r.code " " r.out, "0 main`nAlpha`nBeta`nGamma`n", "__Main runs first, then sub-modules in order of definition")

; 2. #Import runs the imported module before the importing one.
; OLD (alpha.40): "A start, B body, init" (A was created last, so it ran
;      first, and B ran only when GetF was referenced).
r := RunSnippet(Lines(
    "#Module B",
    "Print('B body')",
    "state := 'init'",
    "GetF() => state",
    "#Module A",
    "#Import B {GetF}",
    "Print('A start')",
    "f := GetF",
    "Print(f())"))
Assert.eq(r.code " " r.out, "0 B body`nA start`ninit`n", "#Import runs the imported module before the current one")

; 3. *Lazy leaves the module until its first reference; *NoRun does not run
;    it for the import at all, so the variable is unset when read, and the
;    module then runs in its own turn after __Main.
; OLD (alpha.40): "Invalid import" at load time (exit 12).
r := RunSnippet(Lines(
    "#Module B",
    "Print('B body')",
    "x := 5",
    "#Module C",
    "Print('C body')",
    "y := 6",
    "#Module __Main",
    "#Import B *Lazy {x}",
    "#Import C *NoRun {y}",
    "Print('main start')",
    "Print(x)",
    "try Print(y)",
    "catch as e",
    "    Print(Type(e))"))
Assert.eq(r.code " " r.out, "0 main start`nB body`n5`nUnsetError`nC body`n", "#Import *Lazy runs on first reference, *NoRun not at all")

; 4. `Loop r` runs the module r is lazily imported from (c678a565).
; OLD (alpha.40): "Invalid import" (exit 12), as for section 3, so this does
;      not isolate c678a565 from the *Lazy option itself.
r := RunSnippet(Lines(
    "#Module A",
    "#Import B *Lazy {r}",
    "Print('A start')",
    "Loop r",
    "    Print(A_Index)",
    "#Module B",
    "Print('B body')",
    "r := 2"))
Assert.eq(r.code " " r.out, "0 A start`nB body`n1`n2`n", "Loop r runs the module r comes from")

; 5. A sub-module's body runs in its own thread, so the settings it changes
;    do not become __Main's or the thread defaults.
; OLD (alpha.40): M ran first in the auto-execute thread: "M, main 1 3".
r := RunSnippet(Lines(
    "Print('main ' A_DetectHiddenWindows ' ' A_TitleMatchMode)",
    "SetTimer(() => (Print('timer ' A_DetectHiddenWindows ' ' A_TitleMatchMode), ExitApp()), -50)",
    "#Module M",
    "DetectHiddenWindows(true)",
    "SetTitleMatchMode(3)",
    "Print('M ' A_DetectHiddenWindows ' ' A_TitleMatchMode)"))
Assert.eq(r.code " " r.out, "0 main 0 2`nM 1 3`ntimer 0 2`n", "a sub-module's thread settings stay its own")

; 6. Mod(-0x8000000000000000, -1) is 0 (46ac0ae7, from v2.0.35).
; OLD (alpha.40): "System exception 0xC0000095." (integer overflow), exit 11.
r := RunSnippet(Lines("Print(Mod(-0x8000000000000000, -1))"))
Assert.eq(r.code " " r.out, "0 0`n", "Mod of the smallest Int64 by -1")

; 7. FileGetSize and FileGetTime reject a wildcard pattern (c4a81388, from
;    v2.0.35); FileExist still accepts one.
; OLD (alpha.40): they returned the first matching file's size and time.
r := RunSnippet(Lines(
    "for fn in [FileGetSize, FileGetTime] {",
    "    try fn(A_ScriptDir '\*.ahk'), Print('returned')",
    "    catch as e",
    "        Print(Type(e) ': ' e.Message)",
    "}",
    "Print(FileExist(A_ScriptDir '\*.ahk') != '')"))
Assert.eq(r.code " " r.out, "0 ValueError: Parameter #1 of FileGetSize is invalid.`nValueError: Parameter #1 of FileGetTime is invalid.`n1`n", "FileGetSize and FileGetTime reject wildcards")

; 8. The fork's exit-code contract holds in a sub-module body, which now
;    runs in its own thread after __Main: an uncaught error is exit 10 at
;    its own line, and ExitApp(3) is exit 3. Same codes and line on
;    alpha.40, where the sub-module ran first and "main" was never printed.
r := RunSnippet(Lines("Print('main')", "#Module M", "throw Error('boom')"))
Assert.eq(r.code " " SubStr(r.out, 1, 5), "10 main`n", "an uncaught error in a sub-module body exits 10")
Assert.truthy(InStr(r.out, "(3) : ==> boom"), "and is reported at its own line")
r := RunSnippet(Lines("Print('main')", "#Module M", "ExitApp(3)"))
Assert.eq(r.code " " r.out, "3 main`n", "ExitApp in a sub-module body keeps its code")

Assert.Summary()
