import importlib.util
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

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

    def test_a_job_without_a_target_list_builds_every_library_natively(self):
        workflow = "jobs:\n  engine-macos:\n    strategy:\n      matrix:\n        include:\n          - name: " + fork_progress.ARM64_JOB + "\n"
        directory, root = tree({
            ".github/workflows/anytogether-ci.yml": workflow,
            "core/libs/prx/libc/CMakeLists.txt": "",
            "core/libs/prx/libkernel/CMakeLists.txt": "",
        })
        with directory:
            area = fork_progress.native(root, {"libkernel": [7]})
            tools = fork_progress.tools(root, {"passed": 3, "total": 4, "commit": "abc"})
        self.assertEqual((area["converted"], area["total"], area["waiting"]), (2, 2, 0))
        self.assertEqual([row["name"] for row in tools["rows"]], ["Tests on arm64"])
        self.assertEqual(fork_progress.arm64_targets("env:\n  ARM64_TARGETS: relinker libc\n    name: " + fork_progress.ARM64_JOB, {"libkernel"}), {"relinker", "libc"})
        self.assertEqual(fork_progress.arm64_targets("", {"libc"}), set())

    def test_the_arm64_test_count_comes_from_the_newest_full_run(self):
        runs = {"schedule": [{"databaseId": 1, "headSha": "a" * 40, "url": "u1", "createdAt": "2026-12-22T03:41:00Z"}],
                "workflow_dispatch": [{"databaseId": 2, "headSha": "b" * 40, "url": "u2", "createdAt": "2026-12-22T20:00:00Z"}]}

        def gh(*args):
            if args[:2] == ("run", "list"):
                return json.dumps(runs[args[args.index("--event") + 1]])
            if args[:2] == ("run", "view"):
                return json.dumps({"jobs": [{"name": fork_progress.ARM64_JOB, "conclusion": "success", "databaseId": 9}]})
            return "99% tests passed, 1 tests failed out of 100\n"

        with mock.patch.object(fork_progress, "gh", gh):
            self.assertEqual(fork_progress.arm64_test_run("o/r"), {"passed": 99, "total": 100, "commit": "b" * 11, "url": "u2"})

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
        self.assertIn("Done, waiting to merge is not shown", html)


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

    def test_port_labels_read_the_labels_of_open_pull_requests_only(self):
        heads = [{"label": 129, "sha": "a", "labels": ["arm64-port:libc", "other"]},
                 {"label": "native-arm64", "sha": "b", "labels": ["arm64-port:libkernel"]}]
        self.assertEqual(fork_progress.port_labels(heads), {"libc": [129]})
        self.assertIsNone(fork_progress.port_labels(None))

    def test_native_marks_libraries_open_work_adds_to_the_arm64_build_as_waiting(self):
        directory, root = tree({
            ".github/workflows/anytogether-ci.yml": "env:\n  ARM64_TARGETS: libc\n",
            "core/libs/prx/libc/CMakeLists.txt": "",
            "core/libs/prx/libkernel/CMakeLists.txt": "",
            "core/libs/prx/libSceFiber/CMakeLists.txt": "",
            "core/libs/prx/libSceAudio/CMakeLists.txt": "",
        })
        changes = [{"label": 148, "targets": {"libkernel", "libc"}, "files": {}},
                   {"label": "native-arm64", "targets": {"libkernel"}, "files": {}}]
        with directory:
            area = fork_progress.native(root, {"libSceFiber": [164], "libkernel": [148]}, changes)
        states = {row["name"]: (row["state"], row["prs"]) for row in area["rows"]}
        self.assertEqual(states["libc"], ("direct", []))
        self.assertEqual(states["libkernel"], ("waiting", [148, "native-arm64"]))
        self.assertEqual(states["libSceFiber"], ("progress", [164]))
        self.assertEqual(states["libSceAudio"], ("original", []))
        self.assertEqual((area["converted"], area["total"], area["waiting"]), (1, 4, 1))
        self.assertEqual(area["waiting_from"], "#148 native-arm64")

    def test_graphics_waiting_counts_calls_open_work_removes_once_and_never_beyond_main(self):
        draw = "core/libs/prx/libSceAgcDriver/Execution/src/Draw.cpp"
        other = "core/libs/prx/libSceAgcDriver/Execution/src/Other.cpp"
        directory, root = tree({
            draw: "PFN_vkCmdDraw PFN_vkCmdDispatch PFN_vkCmdCopy\n",
            other: "PFN_vkCmdDraw\n",
        })
        three = "PFN_vkA PFN_vkB PFN_vkC PFN_vkD\n"
        changes = [
            {"label": 1, "targets": set(), "files": {Path(draw): (three, "PFN_vkA\n")}},
            {"label": 2, "targets": set(), "files": {Path(draw): (three, "PFN_vkA PFN_vkB\n"), Path(other): ("PFN_vkA\n", "")}},
            {"label": 3, "targets": set(), "files": {Path("core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm"): ("PFN_vkA\n", "")}},
        ]
        with directory:
            area = fork_progress.graphics(root, None, changes)
        self.assertEqual((area["converted"], area["total"]), (0, 4))
        self.assertEqual(area["waiting"], 4)
        self.assertEqual(area["waiting_from"], "#1 #2")
        rows = {row["name"]: row for row in area["rows"]}
        self.assertEqual(rows[draw]["state"], "waiting")
        self.assertEqual(rows[other]["state"], "waiting")

    def test_partial_waiting_leaves_the_row_original(self):
        draw = "core/libs/prx/libSceAgcDriver/Execution/src/Draw.cpp"
        directory, root = tree({draw: "PFN_vkCmdDraw PFN_vkCmdDispatch\n"})
        changes = [{"label": 9, "targets": set(), "files": {Path(draw): ("PFN_vkA PFN_vkB\n", "PFN_vkA\n")}}]
        with directory:
            area = fork_progress.graphics(root, None, changes)
        row = {r["name"]: r for r in area["rows"]}[draw]
        self.assertEqual((row["state"], row["prs"], area["waiting"]), ("original", [9], 1))
        self.assertIn("open work removes 1 Vulkan calls", row["detail"])

    def test_shaders_and_platform_count_removed_original_lines_as_waiting(self):
        directory, root = tree({
            "core/shader/recompiler/SpirvBackend/a.cpp": "1\n2\n3\n",
            "core/shader/recompiler/MslBackend/b.cpp": "1\n",
            "core/libs/prx/libc/src/a.cpp": "#ifdef __linux__\nx\ny\n#endif\n",
        })
        changes = [{"label": 4, "targets": set(), "files": {
            Path("core/shader/recompiler/SpirvBackend/a.cpp"): ("1\n2\n3\n", "1\n"),
            Path("core/shader/recompiler/MslBackend/b.cpp"): ("1\n2\n", ""),
            Path("core/libs/prx/libc/src/a.cpp"): ("#ifdef __linux__\nx\ny\n#endif\n", ""),
        }}]
        with directory:
            shader_area = fork_progress.shaders(root, None, changes)
            platform_area = fork_progress.platform(root, None, changes)
        self.assertEqual((shader_area["converted"], shader_area["total"], shader_area["waiting"]), (1, 4, 2))
        self.assertEqual((platform_area["waiting"], platform_area["waiting_from"]), (2, "#4"))
        self.assertEqual({r["name"]: r["state"] for r in platform_area["rows"]}["core/libs/prx/libc"], "waiting")

    def test_lowest_keeps_only_the_bottom_of_a_stack(self):
        directory, root = tree({})
        with directory:
            def run(*args):
                return fork_progress.subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, text=True).stdout.strip()
            run("init", "-q", "-b", "main")
            run("config", "user.email", "t@example.invalid")
            run("config", "user.name", "t")
            shas = []
            for name in ("a", "b", "c"):
                (root / name).write_text(name)
                run("add", "-A")
                run("commit", "-q", "-m", name)
                shas.append(run("rev-parse", "HEAD"))
            run("checkout", "-q", "-b", "side", shas[0])
            (root / "d").write_text("d")
            run("add", "-A")
            run("commit", "-q", "-m", "d")
            side = run("rev-parse", "HEAD")
            changes = [{"label": 2, "sha": shas[1]}, {"label": 3, "sha": shas[2]}, {"label": 4, "sha": side}, {"label": 5}]
            self.assertEqual([c["label"] for c in fork_progress.lowest(root, changes)], [2, 4, 5])

    def test_render_keeps_mains_figure_and_draws_waiting_as_its_own_shade(self):
        area = {"title": "Graphics", "what": "w", "note": "n", "command": "c", "unit": "call sites",
                "converted": 25, "total": 100, "waiting": 90, "waiting_from": "#7", "rows": []}
        html = fork_progress.render([area], True, None, True)
        self.assertIn("<strong>Graphics</strong> 25.0% <span class=\"muted\">(25 of 100 call sites direct engine on main)</span>", html)
        self.assertIn(fork_progress.state_cell("waiting") + " +75.0%", html)
        self.assertIn('class="b-direct" style="width:25.00%"', html)
        self.assertIn('class="b-waiting" style="width:75.00%"', html)
        self.assertIn('class="b-original" style="width:0.00%"', html)
        self.assertIn("never counted as direct engine", html)
        without = fork_progress.render([dict(area, waiting=0)], True, None, False)
        self.assertNotIn('class="b-waiting"', without)
        self.assertIn("Done, waiting to merge is not shown", without)

    def test_pending_changes_read_each_head_against_its_merge_base(self):
        directory, root = tree({})
        with directory:
            def run(*args):
                return fork_progress.subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, text=True).stdout.strip()
            run("init", "-q", "-b", "main")
            run("config", "user.email", "t@example.invalid")
            run("config", "user.name", "t")
            draw = root / "core/libs/prx/libSceAgcDriver/src/Draw.cpp"
            draw.parent.mkdir(parents=True)
            draw.write_text("PFN_vkA PFN_vkB\n")
            workflow = root / ".github/workflows/anytogether-ci.yml"
            workflow.parent.mkdir(parents=True)
            workflow.write_text("env:\n  ARM64_TARGETS: libc\n")
            run("add", "-A")
            run("commit", "-q", "-m", "base")
            run("checkout", "-q", "-b", "work")
            draw.write_text("PFN_vkA\n")
            workflow.write_text("env:\n  ARM64_TARGETS: libc libkernel\n")
            (root / "core/libs/prx/libc/tests").mkdir(parents=True)
            (root / "core/libs/prx/libc/tests/T.cpp").write_text("x\n")
            run("commit", "-q", "-am", "work")
            run("add", "-A")
            run("commit", "-q", "-m", "test")
            head = run("rev-parse", "HEAD")
            run("checkout", "-q", "main")
            (root / "README").write_text("main moved on\n")
            run("add", "-A")
            run("commit", "-q", "-m", "main")
            changes = fork_progress.pending_changes(root, [{"label": 5, "sha": head, "labels": []}], remote="none")
        self.assertEqual(len(changes), 1)
        self.assertEqual(changes[0]["sha"], head)
        self.assertEqual(changes[0]["targets"], {"libkernel"})
        self.assertEqual(changes[0]["files"], {Path("core/libs/prx/libSceAgcDriver/src/Draw.cpp"): ("PFN_vkA PFN_vkB\n", "PFN_vkA\n")})
        self.assertIsNone(fork_progress.pending_changes(root, None))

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
