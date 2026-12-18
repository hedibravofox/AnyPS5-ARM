import contextlib
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import performance_console


@contextlib.contextmanager
def console_probe():
    stdout, stderr = mock.Mock(), mock.Mock()
    stdout.fileno.return_value, stderr.fileno.return_value = 10, 11
    with mock.patch.object(performance_console.os, "isatty", return_value=True), \
            mock.patch.object(sys, "stdout", stdout), mock.patch.object(sys, "stderr", stderr):
        yield stdout, stderr


class PerformanceConsoleTests(unittest.TestCase):
    def test_posix_requires_actual_terminal_fds(self):
        stdout, stderr = mock.Mock(), mock.Mock()
        stdout.fileno.return_value, stderr.fileno.return_value = 10, 11
        stdout.isatty.return_value = stderr.isatty.return_value = True
        with mock.patch.object(performance_console.os, "name", "posix"), \
                mock.patch.object(performance_console.os, "isatty", side_effect=(True, False)), \
                mock.patch.object(sys, "stdout", stdout), mock.patch.object(sys, "stderr", stderr):
            with self.assertRaisesRegex(RuntimeError, "both be terminal.*interactive terminal"):
                with performance_console.InteractiveConsole():
                    self.fail("redirected stderr was accepted")
        stdout.close.assert_not_called()
        stderr.close.assert_not_called()

    def test_posix_preserves_parent_streams(self):
        stdout, stderr = mock.Mock(), mock.Mock()
        stdout.fileno.return_value, stderr.fileno.return_value = 10, 11
        with mock.patch.object(performance_console.os, "name", "posix"), \
                mock.patch.object(performance_console.os, "isatty", return_value=True) as isatty, \
                mock.patch.object(sys, "stdout", stdout), mock.patch.object(sys, "stderr", stderr):
            with performance_console.InteractiveConsole() as console:
                self.assertIs(console.stdout, stdout)
                self.assertIs(console.stderr, stderr)
                self.assertEqual(console.provenance, {"kind": "posix-terminal", "verified": True})
            self.assertIs(sys.stdout, stdout)
            self.assertIs(sys.stderr, stderr)
        self.assertEqual(isatty.call_args_list, [mock.call(10), mock.call(11)])
        stdout.close.assert_not_called()
        stderr.close.assert_not_called()

    def test_context_rejects_reentry(self):
        with console_probe():
            with performance_console.InteractiveConsole() as console:
                with self.assertRaisesRegex(RuntimeError, "already active"):
                    console.__enter__()
                self.assertIsNotNone(console.stdout)

    def test_exit_does_not_suppress_exceptions(self):
        with console_probe() as streams:
            with self.assertRaisesRegex(ValueError, "capture failed"):
                with performance_console.InteractiveConsole():
                    raise ValueError("capture failed")
            for stream in streams:
                stream.close.assert_not_called()

    def test_posix_native_child_receives_terminal_fds(self):
        import pty
        primary, secondary = pty.openpty()
        try:
            with os.fdopen(os.dup(secondary), "wb", buffering=0) as stdout, \
                    os.fdopen(os.dup(secondary), "wb", buffering=0) as stderr:
                with mock.patch.object(sys, "stdout", stdout), mock.patch.object(sys, "stderr", stderr):
                    with performance_console.InteractiveConsole() as console:
                        result = subprocess.run([sys.executable, "-c", "import os,sys;assert os.isatty(1) and os.isatty(2)"],
                                                stdout=console.stdout, stderr=console.stderr, timeout=5)
                        self.assertEqual(result.returncode, 0)
                self.assertFalse(stdout.closed)
                self.assertFalse(stderr.closed)
        finally:
            os.close(primary)
            os.close(secondary)


if __name__ == "__main__":
    unittest.main()
