#Requires AutoHotkey v2.1-alpha.40
#SingleInstance Off
; Local comparison only. Each result is elapsed milliseconds for a fixed batch.
; Run with a Console engine and compare medians on the same computer.

if A_Args.Length && A_Args[1] = "pipe" {
    chunk := Format("{:032768}", 0)
    stdout := FileOpen("*", "w", "UTF-8-RAW")
    Loop 1024
        stdout.Write(chunk)
    stdout.Write("`n")
    stdout.Close()
    ExitApp
}

Bench(name, work, count := 1) {
    DllCall("QueryPerformanceFrequency", "int64*", &freq := 0)
    DllCall("QueryPerformanceCounter", "int64*", &start := 0)
    Loop count
        work.Call()
    DllCall("QueryPerformanceCounter", "int64*", &finish := 0)
    Print("{} {:.4f}", name, 1000 * (finish - start) / freq)
}

MakeArray(items, count) {
    str := "["
    Loop count
        str .= items ","
    return str "0]"
}

ReadLongLine() {
    p := ProcessPipe(A_AhkPath, ["/Headless", A_ScriptFullPath, "pipe"])
    line := p.ReadLine(30)
    if StrLen(line) != 33554432 || p.Wait(5) != 0
        throw Error("Expected a 32 MiB line from the benchmark child")
}

ints := MakeArray("0,-17,123456789,9223372036854775807,-9223372036854775808", 16000)
floats := MakeArray("1.0,-1.23e-9,2E+12,9.12345678901234567890123", 10000)
strings := MakeArray('"ok","", "long_value_123456", "multi\n\tword", "🌍日本語"', 6000)
records := MakeArray('{"id":233,"name":"Anne","on":true,"info":["red","green",null],"active":false,"emoji":"🌍日本語"}', 3000)
keywords := MakeArray("true,false,null", 30000)

Bench("validate-int", () => JSON.Validate(ints), 15)
Bench("parse-int", () => JSON.Parse(ints), 12)
Bench("validate-float", () => JSON.Validate(floats), 10)
Bench("parse-float", () => JSON.Parse(floats), 5)
Bench("validate-keywords", () => JSON.Validate(keywords, {Booleans:"native", Null:"native"}), 20)
Bench("parse-strings", () => JSON.Parse(strings), 15)
Bench("parse-records", () => JSON.Parse(records), 15)
Bench("pipe-32MiB", ReadLongLine)
