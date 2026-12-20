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


if __name__ == "__main__":
    unittest.main()
