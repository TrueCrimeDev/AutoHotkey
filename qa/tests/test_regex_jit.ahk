#Requires AutoHotkey v2.1-alpha.40
; test_regex_jit.ahk -- a pattern is JIT-compiled the second time it is used
; (get_compiled_regex in source/lib/regex.cpp). Compiling it must change the
; speed only, so each call below runs several times and has to give the same
; answer every time. Use 1 is always the interpreter.
;
; JIT code has a 32 KB stack of its own. Before RegExExec() retried in the
; interpreter, use 2 of every pattern in section 1 threw Error -27
; (PCRE_ERROR_JIT_STACKLIMIT) after use 1 had matched.
#Include ..\Assert.ahk
#Include ..\Harness.ahk

Rep(str, count) => StrReplace(Format("{:0" count "}", 0), "0", str)

; The results of Uses calls, joined; an exception becomes its type and Extra.
EachUse(fn, uses := 4) {
    out := ""
    Loop uses {
        try out .= fn() " "
        catch as e
            out .= Type(e) "(" e.Extra ") "
    }
    return RTrim(out)
}

; 1. Haystacks that exhaust the JIT stack but not the interpreter.
for name, c in Map(
    "group", ["(?:a|b)*c", Rep("a", 1500) "c", 1],
    "capture", ["(a|b)*c", Rep("a", 1500) "c", 1],
    "anchored", ["^(.|\n)*$", Rep("a", 1500), 1],
    "nested quantifier", ["^(\w+\s?)*$", Rep("ab d ", 600) "x", 1],
    "string literal", ['"(\\.|[^"])*"', '--"' Rep("a", 1500) '"', 3],
    "recursion", ["(\((?:[^()]|(?1))*\))", Rep("(", 1000) Rep(")", 1000), 1]
) {
    want := c[3] " " c[3] " " c[3] " " c[3]
    Assert.eq(EachUse(() => RegExMatch(c[2], c[1])), want, "RegExMatch " name)
}
Assert.eq(EachUse(() => StrLen(RegExReplace("x" Rep("b", 1500) "c.y", "(a|b)*c", "-"))), "4 4 4 4", "RegExReplace falls back too")
Assert.eq(EachUse(() => RegExMatch(Rep("a", 1500) "d", "(a|b)*c")), "0 0 0 0", "no match is still no match")

; 2. Captures, names, start position and options survive the switch to JIT.
Captures() {
    if !RegExMatch("..key = value;", "i)(?<word>K\w+)\s*=\s*(\w+)", &m, 2)
        return "none"
    return m.word "|" m[2] "|" m.Pos[2] "|" m.Len[1] "|" m.Count
}
Assert.eq(EachUse(Captures, 3), "key|value|9|3|2 key|value|9|3|2 key|value|9|3|2", "captures")
Mark() {
    RegExMatch("xb", "x(?:a(*MARK:A)|b(*MARK:B))", &m)
    return m.Mark
}
Assert.eq(EachUse(Mark, 3), "B B B", "(*MARK)")
NoMark() {
    RegExMatch("xc", "x(?:a(*MARK:A)|c)", &m)
    return "[" m.Mark "]"
}
Assert.eq(EachUse(NoMark, 3), "[] [] []", "a match that passes no (*MARK)")
Assert.eq(EachUse(() => RegExReplace("aXbXc", "S)X", "-", &n, 1) n, 3), "a-bXc1 a-bXc1 a-bXc1", "S option, limit and count")

; 3. Callouts run the same number of times on every use, including when the
;    callout itself uses the same pattern and others.
calls := 0
Callout(m, num, pos, hay, needle) {
    global calls += 1
    RegExMatch(hay, "\d+(?C:Inner)x")
    return RegExMatch("zz", "^z+$") ? 0 : 1
}
Inner(*) => 0
CountCalls() {
    global calls := 0
    RegExMatch("12x 345x", "(?:(\d)(?C:Callout))+x", &m)
    return m[0] "/" calls
}
first := CountCalls()
Assert.eq(EachUse(CountCalls, 3), first " " first " " first, "explicit callouts")
Assert.truthy(SubStr(first, -1) > 0, "the callout ran")

; 4. More patterns than the cache holds (100), each used twice.
bad := 0
Loop 2
    Loop 150
        bad += RegExMatch("item" A_Index ";", "^item(" A_Index ");$", &m) != 1 || m[1] != A_Index
Assert.eq(bad, 0, "patterns evicted from the cache recompile")

Assert.Summary()
