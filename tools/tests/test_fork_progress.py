import importlib.util
import tempfile
import unittest
from pathlib import Path

SPEC = importlib.util.spec_from_file_location("fork_progress", Path(__file__).resolve().parents[1] / "fork_progress.py")
fork_progress = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fork_progress)


def tree(files):
    directory = tempfile.TemporaryDirectory()
    root = Path(directory.name)
    for name, text in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    return directory, root


class ForkProgressTests(unittest.TestCase):
    def test_conditioned_lines_follow_branches_and_negation(self):
        text = "\n".join([
            "#if defined(__linux__)", "a", "b", "#else", "c", "#endif",
            "#ifndef __x86_64__", "d", "#else", "e", "f", "#endif",
            "#ifdef __aarch64__", "#if 1", "g", "#endif", "#elif defined(__x86_64__)", "h", "#endif",
            "#ifdef _WIN32", "i", "#endif", "j",
        ])
        counts = fork_progress.conditioned_lines(text)
        self.assertEqual(counts, {"linux": 2, "x86_64": 3, "windows": 1, "arm64": 1})

    def test_native_reads_the_arm64_target_list_and_open_pull_requests(self):
        directory, root = tree({
            ".github/workflows/anytogether-ci.yml": "env:\n  ARM64_TARGETS: relinker libc\n  ARM64_TESTS: 'libc_.*'\n",
            "core/libs/prx/libc/CMakeLists.txt": "",
            "core/libs/prx/libkernel/CMakeLists.txt": "",
            "core/libs/prx/libSceAudio/CMakeLists.txt": "",
            "core/libs/prx/notalibrary/readme.txt": "",
        })
        with directory:
            area = fork_progress.native(root, {"libkernel": [7, 7], "libc": [8]})
        states = {row["name"]: (row["state"], row["prs"]) for row in area["rows"]}
        self.assertEqual(states, {"libc": ("direct", []), "libkernel": ("progress", [7]), "libSceAudio": ("original", [])})
        self.assertEqual((area["converted"], area["total"]), (1, 3))
        self.assertIn("libc_.*", area["note"])

    def test_graphics_counts_vulkan_and_direct_metal_calls_outside_the_layer(self):
        directory, root = tree({
            "CMakeLists.txt": "find_library(MOLTENVK MoltenVK)\n",
            "core/libs/prx/libSceAgcDriver/Execution/src/Draw.cpp": "f<PFN_vkCmdDraw>(); f<PFN_vkCmdDispatch>();\n",
            "core/libs/prx/libSceAgcDriver/Execution/src/Direct.mm": "id<MTLDevice> d; MTLCreateSystemDefaultDevice();\n",
            "core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm": "PFN_vkCmdDraw MTLBuffer\nx\n",
            "core/libs/prx/libSceAgcDriver/tests/Draw.cpp": "PFN_vkCmdDraw\n",
        })
        with directory:
            area = fork_progress.graphics(root, None)
        self.assertEqual((area["converted"], area["total"]), (2, 4))
        states = {row["name"]: row["state"] for row in area["rows"]}
        self.assertEqual(states["MoltenVK in the build"], "original")
        self.assertEqual(states["core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm"], "original")
        self.assertEqual(states["core/libs/prx/libSceAgcDriver/Execution/src/Direct.mm"], "direct")
        self.assertNotIn("core/libs/prx/libSceAgcDriver/tests/Draw.cpp", states)

    def test_moltenvk_absent_is_removed(self):
        directory, root = tree({"CMakeLists.txt": "project(x)\n"})
        with directory:
            area = fork_progress.graphics(root, None)
        self.assertEqual(area["rows"][0]["state"], "removed")

    def test_shaders_share_is_the_direct_backend_lines(self):
        directory, root = tree({
            "core/shader/recompiler/SpirvBackend/a.cpp": "1\n2\n3\n",
            "core/shader/recompiler/MslBackend/b.cpp": "1\n",
        })
        with directory:
            area = fork_progress.shaders(root, None)
        self.assertEqual((area["converted"], area["total"]), (1, 4))

    def test_render_has_a_legend_with_symbols_and_no_progress_claim_without_pull_requests(self):
        directory, root = tree({"CMakeLists.txt": ""})
        with directory:
            html = fork_progress.render(fork_progress.measure(root, None), False)
        for label, symbol in fork_progress.STATES.values():
            self.assertIn(symbol + " " + label, html)
        self.assertIn("In progress is not shown", html)


    def test_tools_lists_non_library_arm64_targets_and_the_test_count(self):
        directory, root = tree({
            ".github/workflows/anytogether-ci.yml": "env:\n  ARM64_TARGETS: relinker libc write_watch_tests\n  ARM64_TESTS: '^(write_watch_.*)$'\n",
            "core/libs/prx/libc/CMakeLists.txt": "",
        })
        with directory:
            area = fork_progress.tools(root, {"passed": 12, "total": 12, "commit": "abc", "url": "u"})
            without = fork_progress.tools(root, None)
        self.assertEqual([row["name"] for row in area["rows"]], ["relinker", "write_watch_tests", "^(write_watch_.*)$"])
        self.assertTrue(all(row["state"] == "direct" for row in area["rows"]))
        self.assertIn("12 of 12 tests passed", area["rows"][-1]["detail"])
        self.assertIsNone(area["total"])
        self.assertEqual(len(without["rows"]), 2)

    def test_ctest_summary_adds_every_summary_line(self):
        log = "x 90% tests passed, 1 tests failed out of 10\ny 100% tests passed, 0 tests failed out of 22\n"
        self.assertEqual(fork_progress.ctest_summary(log), {"passed": 31, "total": 32})
        self.assertEqual(fork_progress.ctest_summary("100% tests passed out of 411\n"), {"passed": 411, "total": 411})
        self.assertIsNone(fork_progress.ctest_summary("no summary"))

    def test_open_pr_targets_reads_port_labels(self):
        replies = {
            ("pr", "list"): '[{"number": 129, "headRefOid": "a", "labels": [{"name": "arm64-port:libc"}, {"name": "other"}]}]',
        }
        original_gh, original_run = fork_progress.gh, fork_progress.subprocess.run
        fork_progress.gh = lambda *args: replies[args[:2]]
        fork_progress.subprocess.run = lambda *args, **kwargs: type("R", (), {"returncode": 1, "stdout": ""})()
        try:
            self.assertEqual(fork_progress.open_pr_targets("o/r"), {"libc": [129]})
        finally:
            fork_progress.gh, fork_progress.subprocess.run = original_gh, original_run

    def test_render_lists_latest_steps_and_a_line_without_a_bar(self):
        directory, root = tree({".github/workflows/anytogether-ci.yml": "env:\n  ARM64_TARGETS: relinker\n"})
        with directory:
            html = fork_progress.render(fork_progress.measure(root, {}), True, [{"number": 5, "title": "feat: a <b>", "mergedAt": "2026-12-20T10:00:00Z"}])
        self.assertIn("<h2>Latest steps</h2>", html)
        self.assertIn("2026-12-20 &nbsp; #5 feat: a &lt;b&gt;", html)
        self.assertIn("<strong>Tools and tests on arm64</strong>", html)
        self.assertLess(html.index("Latest steps"), html.index("Converted share"))

    def test_translator_reads_the_fex_summary_or_says_not_yet_in_ci(self):
        self.assertEqual(fork_progress.fex_summary("x\nFEX asm: 12/20\nFEX asm: 1243/1390\n"), {"passed": 1243, "run": 1390})
        self.assertIsNone(fork_progress.fex_summary("nothing"))
        ran = fork_progress.translator({"passed": 1243, "run": 1390, "commit": "abc"})
        self.assertEqual((ran["converted"], ran["total"], ran["rows"][0]["state"]), (1243, 1390, "direct"))
        waiting = fork_progress.translator(None)
        self.assertIsNone(waiting["total"])
        self.assertEqual(waiting["rows"][0]["detail"], "not yet in CI")
        html = fork_progress.render([waiting], True)
        self.assertIn("<strong>Translator: FEX tests</strong> " + fork_progress.state_cell("original"), html)

if __name__ == "__main__":
    unittest.main()
