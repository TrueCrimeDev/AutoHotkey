#Requires AutoHotkey v2.1-alpha.40
; test_alpha40.ahk -- pins behaviour from upstream v2.1-alpha.40 (tag
; v2.1-alpha.40 = 9d0f7605, released 2026-12-06), merged into the fork as
; 80957d1e. Every fact below was verified against 2.1-alpha.40+Console; the
; "OLD:" note on a section records what 2.1-alpha.39+Console (7d6bc796) did,
; so an assert that only passes here is genuinely pinning the change.
;
; Not pinned: breakpoints on parameter default initializers (153ec986, a
; debugger fix), #SuspendExempt in an imported file (6f7eb00f) and the
; hotstring S option (c4931d1c), which need keyboard input to observe, and
; the re-throw line fix (fc33ad17), which the fork's own error report already
; had (tests/test_runtime_regressions.py test_uncaught_*).
#Include ..\Assert.ahk
#Include ..\Harness.ahk

Lines(parts*) {
    out := ""
    for p in parts
        out .= p "`n"
    return out
}

; 1. A standalone `a ? b() : c()` lets either call return unset, as a
;    standalone `b()` does (26cc6202). An assignment still needs a value.
; OLD (alpha.39): UnsetError "No value was returned." unless the call that
;      ran was the last one in the expression.
r := RunSnippet(Lines(
    "#Requires AutoHotkey v2.1-alpha.39",
    "U() {",
    "}",
    "G() => 5",
    "t := 1, z := 0",
    "t ? U() : G()",
    "z ? G() : U()",
    "z ? G() : t ? U() : G()",
    "t ? z ? G() : U() : G()",
    "try",
    "    x := t ? U() : G()",
    "catch UnsetError",
    "    Print('assign throws')",
    "Print('done')"))
Assert.eq(r.code " " r.out, "0 assign throws`ndone`n", "a standalone ternary permits either branch to return unset")

; 2. Reading an imported function as a value runs its module first
;    (0b4e96b3). Since alpha.41 a plain #Import runs B before A, so the
;    import is *Lazy here (new in alpha.41) to leave B to the reference.
;    On alpha.40 the plain import gave the same output, A being created
;    last and so run first.
; OLD (alpha.39): the reference was resolved at load time without running
;      B, so f() ran before B's body: "This global variable has not been
;      assigned a value." (exit 10).
r := RunSnippet(Lines(
    "#Requires AutoHotkey v2.1-alpha.39",
    "#Module A",
    "#Import B *Lazy {GetF}",
    "Print('A start')",
    "f := GetF",
    "Print(f())",
    "#Module B",
    "Print('B body')",
    "state := 'init'",
    "GetF() => state"))
Assert.eq(r.code " " r.out, "0 A start`nB body`ninit`n", "a reference to an imported function runs the module it comes from")

; 3. CallbackCreate with Float32/Float64 parameters and return values
;    (2ac6bb1f). x64 passes the first four floating-point arguments in
;    xmm0-3 only; DllCall also mirrors them in the integer registers, which
;    hid the bug, so the x64 case calls through a thunk that loads xmm0/xmm1
;    and clears rcx/rdx before jumping to the callback.
; OLD (alpha.39): the callback read the integer registers: 0.0 and 0.0.
r := RunSnippet(Lines(
    "cb := CallbackCreate((a, b) => a + b, , [Float64, Float64, Float64])",
    "Print(DllCall(cb, 'Double', 1.5, 'Double', 2.25, 'Double'))",
    "cb := CallbackCreate((a, b) => a * b, , [Float32, Float32, Float32])",
    "Print(DllCall(cb, 'Float', 1.5, 'Float', 2.0, 'Float'))",
    "cb := CallbackCreate((a, b, c, d, e) => (Print(a '|' b '|' c '|' d '|' e), 0), , [Int32, Float64, Int32, Float64, Float64, Int32])",
    "DllCall(cb, 'Int', 1, 'Double', 2.5, 'Int', 3, 'Double', 4.5, 'Double', 5.5, 'Int')"))
Assert.eq(r.code " " r.out, "0 3.75`n3.0`n1|2.5|3|4.5|5.5`n", "float callback parameters and return values round-trip through DllCall")
if (A_PtrSize = 8) {
    r := RunSnippet(Lines(
        "; mov rax,rcx / movsd xmm0,[rdx] / movsd xmm1,[rdx+8] / xor ecx,ecx / xor edx,edx / jmp rax",
        "code := [0x48,0x89,0xC8, 0xF2,0x0F,0x10,0x02, 0xF2,0x0F,0x10,0x4A,0x08, 0x31,0xC9, 0x31,0xD2, 0xFF,0xE0]",
        "p := DllCall('VirtualAlloc', 'Ptr', 0, 'UPtr', 64, 'UInt', 0x3000, 'UInt', 0x40, 'Ptr')",
        "for i, b in code",
        "    NumPut('UChar', b, p, i - 1)",
        "args := Buffer(16)",
        "NumPut('Double', 1.5, 'Double', 2.25, args)",
        "cb := CallbackCreate((a, b) => a + b, , [Float64, Float64, Float64])",
        "Print(DllCall(p, 'Ptr', cb, 'Ptr', args, 'Double'))",
        "cb := CallbackCreate((a, b) => (Print(a '/' b), 0), , [Float64, Float64, Int32])",
        "DllCall(p, 'Ptr', cb, 'Ptr', args, 'Int')"))
    Assert.eq(r.code " " r.out, "0 3.75`n1.5/2.25`n", "x64 float callback parameters are read from xmm0-3")
}

; 4. Invalid hotstring options are errors (3bcf273d, from v2.0.32). The
;    Hotstring("options") form returned FAIL (0, which is success for an
;    FResult) in upstream's tag, so its error surfaced one line late; the
;    fork returns FR_FAIL.
; OLD (alpha.39): every invalid option was ignored.
r := RunSnippet(Lines(
    "try",
    "    Hotstring(':Q:abc', 'x'), Print('accepted')",
    "catch Error as e",
    "    Print(e.Message ' ' e.Extra)",
    "try {",
    "    Hotstring('RndChars')",
    "    Print('late')",
    "} catch Error as e",
    "    Print(e.Message ' ' e.Extra)",
    "#Hotstring NoMouse",
    "#Hotstring EndChars -()",
    "#Hotstring *0 C1 K-1 SI",
    "Hotstring(':S*:!@#', '123'), Hotstring('EndChars', '-()'), Hotstring('*0 C1 K-1 SI')",
    "Print('valid ok')",
    "ExitApp()"))
Assert.eq(r.code " " r.out, "0 Invalid option. Q:abc`nInvalid option. ndChars`nvalid ok`n", "Hotstring() rejects invalid options at the call")
r := RunSnippet(Lines(
    ":Q:abc::x",
    "Print('loaded')",
    "ExitApp()"))
Assert.eq(r.code " " InStr(r.out, "Invalid option.") " " InStr(r.out, "loaded"), "12 " (InStr(r.out, "Invalid option.") || 1) " 0", "an invalid hotstring option is a load-time error")

; 5. RegEx accepts U+FC00..U+FFFF at the start or end of a pattern or
;    haystack (43a23b87, from v2.0.33).
; OLD (alpha.39, which had v2.0.32's invalid-UTF-16 check): "PCRE execution
;      error."
r := RunSnippet(Lines(
    "for c in [0xFBFF, 0xFC00, 0xFFFD, 0xFFFF]",
    "    Print(RegExMatch(Chr(c) 'a', 'a') RegExMatch('a' Chr(c), 'a') RegExMatch('x' Chr(c) 'y', Chr(c)) RegExMatch('xy' Chr(c), Chr(c) '$'))"))
Assert.eq(r.code " " r.out, "0 2123`n2123`n2123`n2123`n", "RegEx accepts U+FC00..U+FFFF at either end of the pattern and haystack")

; 6. A function's opening brace is rendered with its name (55d6c753), in
;    the error dialog and so in _ScriptGetLines. Other braces are unchanged.
; OLD (alpha.39): "{".
r := RunSnippet(Lines(
    "Outer(a, b := 2) {",
    "    return a",
    "}",
    "if (Outer(1)) {",
    "    x := 1",
    "}",
    "Print(_ScriptGetLines(A_LineFile, 2, 1)[1].Text = 'Outer(' Chr(0x2026) ') {')",
    "Print(_ScriptGetLines(A_LineFile, 5, 1)[1].Text)"))
Assert.eq(r.code " " r.out, "0 1`n{`n", "a function's opening brace line shows the function name")

; 7. Fork fixes for a returned struct over 8 bytes on x64, where the caller
;    passes a hidden pointer to it in the first argument slot (raised in
;    review of fork PR #43; both are upstream code, the same in the tag).
;    a) DllCall copied the stack arguments from parameter 4 on, though only
;       three parameters had gone in registers, so the fourth was dropped.
;    b) A callback read float parameter N from xmmN instead of from the
;       register of its argument slot, N + 1.
; OLD (adb06055, x64): 11|22|33|55|<garbage>; <garbage>|0.0|2.25...|3.5.
r := RunSnippet(Lines(
    "struct Pair {",
    "    a : Float64",
    "    b : Float64",
    "}",
    "cb := CallbackCreate((a, b, c, d, e) => (Print(a '|' b '|' c '|' d '|' e), Pair(a, e)), , [Int64, Int64, Int64, Int64, Int64, Pair])",
    "res := DllCall(cb, Int64, 11, Int64, 22, Int64, 33, Int64, 44, Int64, 55, Pair)",
    "Print(res.a '|' res.b)"))
Assert.eq(r.code " " r.out, "0 11|22|33|44|55`n11.0|55.0`n", "DllCall passes every argument when it returns a struct over 8 bytes")
r := RunSnippet(Lines(
    "struct Pair {",
    "    a : Float64",
    "    b : Float64",
    "}",
    "cb := CallbackCreate((a, b, c, d) => (Print(a '|' b '|' c '|' d), Pair(a + b, c + d)), , [Float64, Float32, Float64, Float64, Pair])",
    "res := DllCall(cb, Float64, 1.5, Float32, 2.25, Float64, 3.5, Float64, 4.75, Pair)",
    "Print(res.a '|' res.b)",
    "cb := CallbackCreate((i, f) => (Print(i '|' f), Pair(i, f)), , [Int32, Float64, Pair])",
    "res := DllCall(cb, Int32, 7, Float64, 8.5, Pair)",
    "Print(res.a '|' res.b)"))
Assert.eq(r.code " " r.out, "0 1.5|2.25|3.5|4.75`n3.75|8.25`n7|8.5`n7.0|8.5`n", "a callback returning a struct over 8 bytes reads its float parameters")

Assert.Summary()
