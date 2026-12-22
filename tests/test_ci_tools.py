"""Engine-independent checks. Run with python -m unittest discover -s tests -p test_ci_tools.py."""

import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools import check_all, ci_scope, lcov_summary


class PullRequestChecks(unittest.TestCase):
    def test_only_known_docs_and_client_files_can_skip_windows(self):
        docs = ["README.md", "docs/notes.md", "website/.vitepress/config.mts",
                "website/public/images/sample.png", ".github/workflows/docs-pages.yml"]
        self.assertEqual(ci_scope.scope(docs), "docs")
        clients = ["debugger-tool/dbgp-protocol/index.cjs", "debugger-tool/mcp-server/src/index.ts",
                   "debugger-tool/ahk-error-agent/package-lock.json"]
        for path in clients:
            self.assertEqual(ci_scope.scope([*docs, path]), "clients")
        for path in ("website/public/examples/demo.AHK", "debugger-tool/mcp-server/scripts/outline.ahk",
                     "debugger-tool/mcp-ahk/tests/conformance_native.py", "CMakeLists.txt",
                     ".github/workflows/build.yml", "source/json.cpp", "unknown"):
            with self.subTest(path=path):
                self.assertEqual(ci_scope.scope([*docs, *clients, path]), "full")

    def test_missing_or_empty_diff_runs_everything(self):
        for code, data in ((128, b""), (0, b""), (1, b"README.md\0"), (0, b"README.md\0source/x")):
            with patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], code, data)):
                with contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(ci_scope.pr_scope("base"), "full")

    def test_rename_and_newlines_in_the_merge_diff(self):
        data = b"website/public/line\nbreak.txt\0docs/notes.md\0"
        with patch.object(subprocess, "run") as git:
            git.return_value = subprocess.CompletedProcess([], 0, data)
            self.assertEqual(ci_scope.pr_scope("base"), "docs")
            self.assertIn("--no-renames", git.call_args.args[0])
            # The old path of a source renamed to a document still needs a build.
            git.return_value = subprocess.CompletedProcess([], 0, data + b"source/script.cpp\0")
            self.assertEqual(ci_scope.pr_scope("base"), "full")


class TempTree(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()

    def write(self, path, text=""):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path


class ToolFixtures(TempTree):
    def test_check_discovery_prunes_ignored_trees_and_accepts_individual_files(self):
        wanted = [self.write(p) for p in ("a.AHK", "qa/tests/test_x.ahk", "tests/Test.ahk",
                                         "tests/run.ahk", "tests/core.test.ahk")]
        excluded = [self.write(p) for p in ("tests/invalid.ahk", "tests/nested/sub.test.ahk",
                                             "qa/fixtures/bad.ahk", "build_x64/sub/x.ahk", ".cache/x.ahk",
                                             "clone/x.ahk", "worktree/sub/x.ahk", "file.txt")]
        self.write("worktree/.GiT" if os.name == "nt" else "worktree/.git", "gitdir: elsewhere")
        (self.root / "clone/.git").mkdir()
        self.write(".git/HEAD", "project")
        with patch.object(check_all, "ROOT", self.root):
            self.assertEqual(check_all.collect([self.root]), sorted(wanted))
            self.assertEqual(check_all.collect([*wanted, *excluded]), sorted(wanted))
            self.assertEqual(check_all.collect([self.root / "qa", self.root, *wanted]), sorted(wanted))
            self.assertEqual(check_all.collect([p.parent for p in excluded[:-1]]),
                             sorted(p for p in wanted if p.parent == self.root / "tests"))

    def test_check_accepts_worker_option_between_engine_and_files(self):
        engine = self.write("engine.exe")
        script = self.write("qa/test example.ahk")
        args = ["check_all.py", str(engine), "-j", "1", str(script)]
        with patch.object(check_all, "ROOT", self.root), patch.object(sys, "argv", args), \
                patch.object(check_all, "check", return_value=(script, [])) as check, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(check_all.main(), 0)
            check.assert_called_once_with(engine, script)

    def test_lcov_merges_each_input_once_even_on_rerun(self):
        keep = self.write("qa/Assert.ahk")
        drop = self.write("qa/Other.ahk")
        trace = f"SF:{keep}\nDA:2,1,checksum\nDA:1,0\nend_of_record\nSF:{drop}\nDA:1,9\nend_of_record\n"
        first = self.write("coverage/one.lcov", trace)
        self.write("coverage/sub/two.lcov", trace + f"SF:{keep}\nDA:2,1\nend_of_record\n")
        merged = self.root / "coverage/merged.lcov"
        badge = self.root / "badge.json"
        args = ["lcov_summary.py", str(self.root / "coverage/**/*.lcov"), str(first),
                "--root", str(self.root), "--include", "^qa/", "--exclude", "Other",
                "--out", str(merged), "--badge", str(badge)]
        with patch.dict(os.environ, GITHUB_STEP_SUMMARY=""), contextlib.redirect_stdout(io.StringIO()):
            for _ in range(2):
                with patch.object(sys, "argv", args):
                    self.assertEqual(lcov_summary.main(), 0)
                self.assertEqual(merged.read_text(encoding="utf-8"),
                                 "SF:qa/Assert.ahk\nDA:1,0\nDA:2,3\nLF:2\nLH:1\nend_of_record\n")
                self.assertEqual(json.loads(badge.read_text(encoding="utf-8"))["message"], "50%")
            with patch.object(sys, "argv", args + ["--min", "51"]), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(lcov_summary.main(), 1)
            with patch.object(sys, "argv", args + ["--include", "missing"]), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(lcov_summary.main(), 2)


@unittest.skipUnless(shutil.which("cmake") and shutil.which("git"), "needs cmake and git on PATH")
class BuildRevision(TempTree):
    """cmake/BuildRevision.cmake decides what an engine's --version says it was built from."""

    def git(self, *args):
        subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", *args],
                       cwd=self.root / "repo", check=True, capture_output=True)

    def revision(self, source="repo"):
        header = self.root / "revision.h"
        script = Path(__file__).resolve().parents[1] / "cmake" / "BuildRevision.cmake"
        # The temporary directory may itself be inside a repository.
        env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(self.root))
        subprocess.run(["cmake", f"-DGIT={shutil.which('git')}", f"-DSOURCE_DIR={self.root / source}",
                        f"-DOUTPUT={header}", "-P", str(script)], check=True, capture_output=True, env=env)
        text = header.read_text(encoding="utf-8")
        self.assertRegex(text, r'^#define AHK_BUILD_REVISION "[^"]+"\n$')
        return text.split('"')[1]

    def test_revision_follows_the_working_tree(self):
        source = self.write("repo/source.cpp", "int a;\n")
        self.git("init", "-q")
        self.git("add", ".")
        self.git("commit", "-qm", "one")
        clean = self.revision()
        self.assertRegex(clean, "^[0-9a-f]{12}$")

        # An unchanged tree must not touch the header, or every build would relink.
        header = self.root / "revision.h"
        os.utime(header, (1, 1))
        self.assertEqual(self.revision(), clean)
        self.assertEqual(header.stat().st_mtime, 1)

        # Neither kind of tag replaces the commit, and untracked files are not source changes.
        self.git("tag", "light")
        self.git("tag", "-am", "annotated", "v1")
        self.write("repo/untracked.txt")
        self.assertEqual(self.revision(), clean)

        # An edit counts before it is staged: .git/index has not changed at this point.
        source.write_text("int b;\n", encoding="utf-8")
        self.assertEqual(self.revision(), clean + "-dirty")
        self.git("commit", "-qam", "two")
        self.assertRegex(self.revision(), "^[0-9a-f]{12}$")
        self.assertNotEqual(self.revision(), clean)

    def test_source_archive_without_git(self):
        self.write("archive/source.cpp")
        self.assertEqual(self.revision("archive"), "unknown")


if __name__ == "__main__":
    unittest.main()
