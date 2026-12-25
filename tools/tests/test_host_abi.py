from pathlib import Path
import contextlib
import io
import json
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/translator"))
import host_abi as tool

APPLE_CLANG = unittest.skipUnless(sys.platform == "darwin", "needs Apple's clang, which compiles for arm64 and x86-64 macOS")

LONG_DOUBLE = """#include "prx/libc/include/X87LongDouble.hpp"
#include <mach/mach.h>

extern "C" {

X87LongDouble Scaled_nid_postfix(double* value, X87LongDouble factor) {
    asm volatile("fadd %d[a], %d[a], %d[a]" : [a] "+w"(*value) : : "memory");
    return factor;
}

unsigned long long Counter_nid_postfix(const arm_thread_state64_t* state) { return state->__x[1]; }

}
"""


class HostAbiTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def tables(self, name, text):
        source = self.root / name
        source.write_text(text)
        output = self.root / "tables.c"
        result = subprocess.run([sys.executable, str(ROOT / "tools/translator/host_abi.py"), str(output), "--sources", str(source), "--jobs", "1"], capture_output=True, text=True)
        return result, output

    def test_assembly_with_operands_goes_and_names_stay(self):
        text = 'int f(void) __asm__("_g");\nint h() { asm volatile("a:)" : "=r"(x)\n : "r"(y)); char c = \':\'; return 1\'000; }\nasm(".text");\n'
        self.assertEqual(tool.without_assembly(text), 'int f(void) __asm__("_g");\nint h() { \n; char c = \':\'; return 1\'000; }\nasm(".text");\n')

    @APPLE_CLANG
    def test_libc_long_double_is_the_compilers_own_for_the_guest(self):
        source = self.root / "scaled.cpp"
        source.write_text(LONG_DOUBLE)
        command = ["clang++", "-arch", "arm64", "-std=c++20", "-I", str(ROOT / "core/libs"), "-c", str(source), "-o", "scaled.o"]
        entry = {"directory": str(self.root), "file": str(source), "command": shlex.join(command)}
        _, host, guest, failure = tool.compare(entry, tool.guest_macros())
        self.assertIsNone(failure)
        self.assertEqual(sorted(host[1]), sorted(guest[1]))
        self.assertEqual(guest[1]["Scaled_nid_postfix"]["result"], "x86_fp80")
        self.assertNotIn("x86_fp80", host[1]["Scaled_nid_postfix"]["result"])

    @APPLE_CLANG
    def test_a_source_that_does_not_compile_ends_the_run_without_a_table(self):
        (self.root / "tables.c").write_text("old")
        result, output = self.tables("broken.c", "int Broken(void) { return missing; }\n")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("broken.c: arm64:", result.stderr)
        self.assertFalse(output.exists())

    def test_one_source_that_fails_on_either_side_leaves_no_table(self):
        output, report = self.root / "tables.c", self.root / "tables.txt"
        lowered = tool.definitions_of("define void @Good_nid_postfix() {\n")
        for side in ("arm64", "x86-64"):
            with self.subTest(side=side):
                output.write_text("old")
                outcomes = {"good.c": (lowered, lowered, None), "bad.c": (None, None, f"{side}: error: broken")}
                compare = lambda entry, macros: (entry["file"], *outcomes[Path(entry["file"]).name])
                errors = io.StringIO()
                with mock.patch.object(tool, "guest_macros", list), mock.patch.object(tool, "compare", compare), contextlib.redirect_stderr(errors), \
                     mock.patch.object(sys, "argv", ["host_abi.py", str(output), "--report", str(report), "--jobs", "1", "--sources", str(self.root / "good.c"), str(self.root / "bad.c")]):
                    with self.assertRaises(SystemExit) as stopped:
                        tool.main()
                self.assertIn("1 of 2 sources do not compile", str(stopped.exception.code))
                self.assertIn(f"bad.c: {side}: error: broken", errors.getvalue())
                self.assertIn(f"bad.c: {side}: error: broken", report.read_text())
                self.assertFalse(output.exists())

    def test_the_sources_come_from_ninja_and_not_from_an_older_list(self):
        root = self.root.resolve()
        build, sources = root / "build", root / "core/libs/prx/libc"
        build.mkdir()
        (build / "CMakeCache.txt").write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\n")
        entries = [{"directory": str(build), "file": str(sources / name), "command": f"clang -c {name}", "output": "core/libc.o"} for name in ("old.c", "new.c")]
        (build / "compile_commands.json").write_text(json.dumps(entries[:1]))
        with mock.patch.object(tool.subprocess, "run", return_value=mock.Mock(stdout=json.dumps(entries))) as ninja:
            self.assertEqual([Path(entry["file"]).name for entry in tool.commands(build, None)], ["old.c", "new.c"])
        self.assertEqual(ninja.call_args.args[0], ["ninja", "-C", str(build), "-t", "compdb"])


if __name__ == "__main__":
    unittest.main()
