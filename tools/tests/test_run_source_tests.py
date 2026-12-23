import contextlib
import importlib.util
import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SPEC = importlib.util.spec_from_file_location("run_source_tests", Path(__file__).resolve().parents[1] / "run_source_tests.py")
source_tests = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(source_tests)


class SourceTests(unittest.TestCase):
    def run_in(self, files, *arguments):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name, text in files.items():
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text(text)
            subprocess.run(["git", "init", "-q", directory], check=True)
            subprocess.run(["git", "-C", directory, "add", "-A"], check=True)
            output = io.StringIO()
            with mock.patch.object(source_tests, "CHECKS", ()), contextlib.redirect_stdout(output):
                code = source_tests.main(["--root", directory, "--jobs", "2", *arguments])
            return code, output.getvalue()

    def test_a_new_script_runs_without_being_listed(self):
        code, output = self.run_in({"tools/tests/test_new.py": "", "tools/tests/helper.py": "raise SystemExit(1)"})
        self.assertEqual(code, 0)
        self.assertIn("Source tests: 1/1 passed", output)

    def test_a_failure_shows_its_output_and_fails_the_run(self):
        code, output = self.run_in({"tools/tests/test_bad.py": "print('the reason')\nraise SystemExit(1)", "tools/tests/test_good.py": ""})
        self.assertEqual(code, 1)
        self.assertIn("FAILED tools/tests/test_bad.py", output)
        self.assertIn("the reason", output)
        self.assertIn("Source tests: 1/2 passed", output)

    def test_a_script_that_hangs_fails(self):
        code, output = self.run_in({"tools/tests/test_hang.py": "import time\ntime.sleep(60)"}, "--timeout", "1")
        self.assertEqual(code, 1)
        self.assertIn("still running after 1 s", output)

    def test_quick_leaves_out_only_the_slow_scripts(self):
        root = source_tests.ROOT
        every, quick = set(source_tests.commands(root, False)), set(source_tests.commands(root, True))
        self.assertEqual({command[0] for command in every - quick}, source_tests.SLOW)
        self.assertIn(("tools/check_test_registration.py", "--scripts"), quick)

    def test_the_named_scripts_exist(self):
        listed = set(source_tests.scripts(source_tests.ROOT))
        self.assertLessEqual(source_tests.SLOW | source_tests.NEED_A_BUILD, listed)


if __name__ == "__main__":
    unittest.main()
