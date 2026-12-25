from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/translator"))
import host_abi as tool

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

    def test_a_source_that_does_not_compile_ends_the_run_without_a_table(self):
        (self.root / "tables.c").write_text("old")
        result, output = self.tables("broken.c", "int Broken(void) { return missing; }\n")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("broken.c: arm64:", result.stderr)
        self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
