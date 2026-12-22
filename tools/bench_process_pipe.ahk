#Requires AutoHotkey v2.1-alpha.40
#SingleInstance Off
PipeBenchmark.Run()

class PipeBenchmark {
    static Run() {
        local count, sample, bulk, text
        if A_Args.Length {
            count := Integer(A_Args[1])
            text := Format("{:0100}", 1) Chr(10)
            Loop 10
                text .= text
            Loop count // 1024
                FileAppend(text, "*", "UTF-8-RAW")
            return
        }
        Print("lines readline_ms read_split_ms")
        for count in [4096, 8192, 16384] {
            Loop 3 {
                sample := this.Measure(count, false)
                bulk := this.Measure(count, true)
                Print("{} {} {}", count, sample, bulk)
            }
        }
    }

    static Measure(count, bulk) {
        local child, startTime, endTime, freq, length := 0, line, parts
        child := ProcessPipe(A_AhkPath, ["/Headless", A_ScriptFullPath, count])
        try {
            if child.Wait(6) != 0
                ExitApp(1)
            DllCall("QueryPerformanceFrequency", "Int64*", &freq := 0)
            DllCall("QueryPerformanceCounter", "Int64*", &startTime := 0)
            if bulk {
                parts := StrSplit(child.Read(), Chr(10))
                if parts.Length != count + 1 || parts.Pop() != ""
                    ExitApp(3)
                for line in parts
                    length += StrLen(line)
            } else {
                Loop count
                    length += StrLen(child.ReadLine(1))
            }
            DllCall("QueryPerformanceCounter", "Int64*", &endTime := 0)
            if length != count * 100 || !child.AtEOF
                ExitApp(2)
            return Round((endTime - startTime) * 1000 / freq, 2)
        } finally {
            if child.Running
                child.Kill()
        }
    }
}
