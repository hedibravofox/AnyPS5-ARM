import contextlib
import importlib.util
import io
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SCRIPT = Path(__file__).resolve().parents[2] / ".github/mac-ci/failed_tries.py"
spec = importlib.util.spec_from_file_location("failed_tries", SCRIPT)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

PROGRAM = """import pathlib, sys
name, needed = sys.argv[1], int(sys.argv[2])
count = pathlib.Path(__file__).with_name(name + ".count")
number = int(count.read_text()) + 1 if count.exists() else 1
count.write_text(str(number))
print(f"{name} says {number}")
print("\\n".join(f"line {index} of {name} {number}" for index in range(900)), flush=True)
sys.exit(77 if name == "skips" else 0 if number >= needed else 1)
"""


class FailedTriesTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))

    def run_tool(self, *logs):
        out, summary = io.StringIO(), self.folder / "summary.md"
        out.reconfigure = lambda **_: None
        with mock.patch.object(sys, "argv", ["failed_tries.py", "--summary", str(summary), *map(str, logs)]), contextlib.redirect_stdout(out):
            self.assertEqual(tool.main(), 0)
        return out.getvalue(), summary.read_text() if summary.exists() else ""

    def write(self, text):
        log = self.folder / "ctest.log"
        log.write_text(text, encoding="utf-8")
        return log

    def test_every_try_of_a_real_run(self):
        ctest = shutil.which("ctest")
        if ctest is None:
            self.skipTest("no ctest")
        (self.folder / "program.py").write_text(PROGRAM)
        tests = {"passes": 1, "second_try": 2, "never": 99, "skips": 1}
        listing = [f'add_test({name} "{sys.executable}" "{self.folder / "program.py"}" {name} {needed})' for name, needed in tests.items()]
        (self.folder / "CTestTestfile.cmake").write_text("\n".join([*listing, "set_tests_properties(skips PROPERTIES SKIP_RETURN_CODE 77)", ""]))
        result = subprocess.run([ctest, "--test-dir", str(self.folder), "--parallel", "3", "--repeat", "until-pass:3", "--output-on-failure"], capture_output=True, text=True, timeout=50)
        text, summary = self.run_tool(self.write(result.stdout))
        for name, tries in {"second_try": 1, "never": 3}.items():
            self.assertEqual(text.count(f"===== {name}, try "), tries, name)
            for number in range(1, tries + 1):
                self.assertIn(f"{name} says {number}\nline 0 of {name} {number}\n", text)
                self.assertIn(f"line 899 of {name} {number}\n", text)
        self.assertNotIn("passes", text)
        self.assertNotIn("===== skips", text)
        self.assertIn("### 1 tests passed only on a retry\n- `second_try`", text)
        self.assertEqual(summary, "### 1 tests passed only on a retry\n- `second_try`\n")

    def test_what_a_test_prints_is_not_taken_for_a_result(self):
        text, _ = self.run_tool(self.write("""Test project /build
    Start 7: outer
1/2 Test #7: outer ....***Failed    0.10 sec
1/1 Test #9: inner ....   Passed    0.01 sec
100% sure

    Start 8: other
2/2 Test #8: other ....***Failed  Required regular expression not found. Regex=[ok
]  1.20 sec
    Start 8: other
    Test #8: other ....***Timeout   2.00 sec
last

    Start 8: other
    Test #8: other ....Subprocess aborted***Exception:   0.30 sec
0% tests passed, 2 tests failed out of 2
after
"""))
        self.assertIn("===== outer, try 1: Failed after 0.10 s =====\n1/1 Test #9: inner ....   Passed    0.01 sec\n100% sure\n", text)
        self.assertIn("===== other, try 1: Failed  Required regular expression not found. Regex=[ok =====\n]  1.20 sec\n", text)
        self.assertIn("===== other, try 2: Timeout after 2.00 s =====\nlast\n", text)
        self.assertIn("===== other, try 3: Subprocess aborted Exception: after 0.30 s =====\n(no output)\n", text)
        self.assertNotIn("after\n\n", text)

    def test_tests_that_never_ended(self):
        text, summary = self.run_tool(self.write("    Start 1: hangs (run 1/3)\n    Start 2: ends (run 1/3)\n1/2 Test #2: ends ....   Passed    0.01 sec\n"))
        self.assertIn("### 1 tests had not ended when ctest stopped\n- `hangs`", text)
        self.assertIn("`hangs`", summary)

    def test_a_log_that_only_gives_names(self):
        ordinary = self.write("    Start 1: ordinary (run 1/3)\n1/1 Test #1: ordinary ....***Failed    0.01 sec\nits output\n    Start 1: ordinary (run 2/3)\n    Test #1: ordinary ....   Passed    0.01 sec\n")
        gpu = self.folder / "gpu.log"
        gpu.write_text(ordinary.read_text().replace("ordinary", "gpu"))
        text, summary = self.run_tool("--names-only", ordinary, "--names-only", self.folder / "missing.log", gpu)
        self.assertEqual(text.count("its output"), 1)
        self.assertNotIn("===== ordinary", text)
        self.assertIn("===== gpu, try 1", text)
        self.assertEqual(summary, "### 2 tests passed only on a retry\n- `gpu`\n- `ordinary`\n")

    def test_nothing_to_say(self):
        text, summary = self.run_tool(self.write("    Start 1: good\n1/1 Test #1: good ....   Passed    0.01 sec\n"), self.folder / "missing.log")
        self.assertIn("no failed try", text)
        self.assertIn("No test needed a retry to pass", text)
        self.assertEqual(summary, "")


if __name__ == "__main__":
    unittest.main()
