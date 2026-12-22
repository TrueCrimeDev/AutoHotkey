# CLI & PowerShell

Use the Console-subsystem executable for terminal work. It attaches to the terminal, receives stdin, and lets PowerShell wait for completion. The GUI executable remains useful for normal desktop launches.

## Commands

```powershell
ahk --help
ahk --version
ahk --capabilities
ahk run .\hello.ahk
ahk check .\hello.ahk
ahk check --strict .\src .\tests
ahk test --timeout=60 .\tests.ahk
ahk -e "Print('hi')"
ahk repl
ahk mcp
```

`run` is optional: `ahk hello.ahk` also executes the file. Global flags can precede the command. Arguments after the script path belong to the script, through `A_Args`. Use `--` for a filename that would otherwise look like a flag or command.

`check` accepts any number of files, folders and wildcards. Folders are searched for `.ahk` files, apart from dot-folders and `node_modules`. The exit code is `13` if any file fails or a path matches nothing. A call to a function that does not exist is only a warning, so add `--strict` in CI to fail on warnings as well.

`--timeout=SECONDS` stops `run` or `test` when a script hangs, reports the line it was on and exits `124`.

`-e` runs code from the command line, and each further `-e` adds a line. Use single quotes inside the code, because Windows PowerShell 5.1 strips inner double quotes.

## Paths with spaces

```powershell
& 'C:\Program Files\AHK Console\AutoHotkey64Console.exe' /Headless 'C:\My Scripts\hello.ahk'
$code = $LASTEXITCODE
```

Capture `$LASTEXITCODE` immediately after the native command. Later native programs can replace it.

## Shells and streams

```powershell
ahk /Headless /Diag=json .\hello.ahk 1>result.txt 2>diagnostics.jsonl
```

Windows PowerShell 5.1 and PowerShell 7 differ in native redirection and encoding behavior. If exact UTF-8 bytes matter, choose an explicit encoding/byte-preserving subprocess API and verify it. Do not assume a shell redirect preserves the engine's original encoding.

In WSL, invoke the Windows executable through `/mnt/c/...`, but pass Windows script paths to the Windows interpreter when needed. Python running under Linux expects Linux paths; Windows Python expects Windows paths.

## Headless is a launch behavior

`/Headless` logs prompts and automatic answers to `stderr`. It selects the default `MsgBox` button (possibly Yes), accepts the default `InputBox` value and cancels `FileSelect` and `DirSelect`. Custom GUIs and native calls can still block. `/Trace` alone leaves dialogs interactive.
