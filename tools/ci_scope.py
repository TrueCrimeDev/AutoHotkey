"""Select PR checks from the full merge diff. Unrecognized changes run everything."""

import subprocess
import sys


CLIENT_DIRS = ("debugger-tool/dbgp-protocol/", "debugger-tool/mcp-server/",
               "debugger-tool/ahk-error-agent/")


def scope(paths):
    if not paths:
        return "full"
    result = "docs"
    for path in paths:
        # check_all.py includes downloadable examples and client scripts too.
        if path.lower().endswith(".ahk"):
            return "full"
        if (path.endswith(".md") or path.startswith("website/")
                or path == ".github/workflows/docs-pages.yml"):
            continue
        if path.startswith(CLIENT_DIRS) and path.endswith((".ts", ".js", ".mjs", ".cjs", ".json", ".sh")):
            result = "clients"
            continue
        return "full"
    return result


def pr_scope(base):
    # Show both sides of renames so moving a source file into docs counts as
    # deleting it. NUL separators preserve spaces and newlines in filenames.
    diff = subprocess.run(["git", "diff", "--no-renames", "--name-only", "-z", base, "HEAD", "--"],
                          stdout=subprocess.PIPE)
    if diff.returncode or not diff.stdout.endswith(b"\0"):
        print("Could not read the PR diff. Running all checks.", file=sys.stderr)
        return "full"
    return scope(diff.stdout.decode("utf-8", "surrogateescape").split("\0")[:-1])


if __name__ == "__main__":
    print(f"scope={pr_scope(sys.argv[1])}")
