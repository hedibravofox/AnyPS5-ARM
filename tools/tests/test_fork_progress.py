import contextlib
import importlib.util
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SPEC = importlib.util.spec_from_file_location("fork_progress", Path(__file__).resolve().parents[1] / "fork_progress.py")
fork_progress = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fork_progress)

DRAW = "core/libs/prx/libSceAgcDriver/Graphics/src/Draw.cpp"
OTHER = "core/libs/prx/libSceAgcDriver/Graphics/src/Other.cpp"
METAL = "core/libs/prx/libSceAgcDriver/Execution/src/MetalDraw.mm"
MSL = "core/shader/recompiler/MslBackend/src/MslEmitter.cpp"
DEVICE = "core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp"
RECOMPILER = "core/shader/recompiler/Recompiler.cpp"
WORKFLOW = ".github/workflows/anytogether-ci.yml"
KNOWN = ".github/anytogether-ci/ctest-known-failures.txt"
DEFAULT = 'static const bool mslModules = [] {\n const char* backend = std::getenv("APS5_SHADER_BACKEND");\n const std::string_view chosen = backend == nullptr || *backend == \'\\0\' ? "msl" : backend;\n return chosen == "msl";\n}();\n'
GATE = 'if (request.target.mslModules) {\n const char* kind = request.shader.stage == ShaderStage::Compute ? "compute" : nullptr;\n}\n'


def call(name):
    return 'context.Function<PFN_vk' + name + '>("vk' + name + '")(commands);\n'


def tree(files):
    directory = tempfile.TemporaryDirectory()
    root = Path(directory.name)
    for name, text in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    return directory, root


def change(label, files):
    return {"label": label, "files": {Path(name): texts for name, texts in files.items()}}


def graphics(files, changes=None, start=10):
    directory, root = tree(files)
    with directory, mock.patch.dict(fork_progress.GRAPHICS_START, calls=start):
        return fork_progress.graphics(root, changes)


def platform(files, changes=None):
    directory, root = tree(files)
    with directory, mock.patch.dict(fork_progress.PLATFORM_START, linux=6, x86_64=4):
        return fork_progress.platform(root, changes)


def shaders(files, changes=None):
    directory, root = tree(files)
    with directory:
        return fork_progress.shaders(root, changes, ("abc", {"Add", "Swap", "Min"}))


class Repository:
    def __init__(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.run("init", "-q", "-b", "main")
        self.run("config", "user.email", "t@example.invalid")
        self.run("config", "user.name", "t")

    def run(self, *args):
        return subprocess.run(["git", "-C", str(self.root), *args], check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, files):
        for name, text in files.items():
            path = self.root / name
            if text is None:
                path.unlink()
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        self.run("add", "-A")
        self.run("commit", "-q", "--allow-empty", "-m", "c")
        return self.run("rev-parse", "HEAD")

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.directory.cleanup()


class GraphicsTests(unittest.TestCase):
    def test_each_call_site_counts_once_and_messages_and_tables_do_not(self):
        text = "\n".join([
            'check(context.Function<PFN_vkCreateFence>("vkCreateFence")(device), "vkCreateFence");',
            'context.Resolved(&DeviceFunctions::cmdDraw, "vkCmdDraw")(commands);',
            'context.tracked(&DeviceFunctions::cmdSetScissor, "vkCmdSetScissor")(commands);',
            'function(cmdDispatch, "vkCmdDispatch")(commands);',
            'reinterpret_cast<PFN_vkDestroyDevice>(deviceProc(device, "vkDestroyDevice"))(device);',
            'NativeFunction<PFN_vkCreateImage>(context,\n    "vkCreateImage")(device);',
            'vkQueueSubmit(queue);',
            'return "vkBindBufferMemory";',
            'std::array names{"vkCmdDraw", "vkCmdDispatch"};',
            'use("vkCmdDraw", &CmdDraw);',
            'Wrapper<Slot::CmdDraw, PFN_vkCmdDraw>("vkCmdDraw", &checkpointed);',
            '// vkCmdCopyBuffer(a, b)',
        ])
        self.assertEqual(fork_progress.vulkan_calls(Path(DRAW), text), 7)

    def test_the_share_is_what_is_gone_since_the_start(self):
        area = graphics({DRAW: call("CmdDraw") * 6 + "Metal::Dispatch(commands);\n"})
        self.assertEqual((area["converted"], area["total"], area["problem"]), (4, 10, None))
        self.assertIn("1 direct Metal calls", area["note"])

    def test_it_reaches_the_end_only_without_vulkan_calls(self):
        self.assertEqual(graphics({DRAW: call("CmdDraw")})["converted"], 9)
        done = graphics({DRAW: "Metal::Dispatch(commands);\n"})
        self.assertEqual((done["converted"], done["total"]), (10, 10))

    def test_adding_metal_code_does_not_raise_the_share(self):
        before = graphics({DRAW: call("CmdDraw") * 6})
        after = graphics({DRAW: call("CmdDraw") * 6 + "Metal::Dispatch(c);\n" * 50, METAL: "id<MTLDevice> device;\n" * 500})
        self.assertEqual((before["converted"], before["total"]), (after["converted"], after["total"]))

    def test_moving_calls_into_a_metal_file_does_not_raise_the_share(self):
        self.assertEqual(graphics({DRAW: "", METAL: call("CmdDraw") * 6})["converted"], graphics({DRAW: call("CmdDraw") * 6})["converted"])

    def test_more_calls_than_at_the_start_are_no_progress(self):
        area = graphics({DRAW: call("CmdDraw") * 12})
        self.assertEqual((area["converted"], area["total"]), (0, 12))

    def test_tests_are_not_counted_and_missing_sources_are_not_a_finished_goal(self):
        self.assertEqual(graphics({DRAW: "", "core/libs/prx/libSceAgcDriver/tests/T.cpp": call("CmdDraw")})["converted"], 10)
        self.assertIsNotNone(graphics({})["problem"])

    def test_open_work_counts_once_per_file_and_never_more_than_main_has(self):
        three = call("A") * 3
        area = graphics({DRAW: three, OTHER: call("A")}, [
            change(1, {DRAW: (three + call("A"), "")}),
            change(2, {DRAW: (three, call("A")), OTHER: (call("A"), "")}),
        ])
        self.assertEqual((area["waiting"], area["waiting_from"]), (4, "#1 #2"))
        self.assertEqual({row["name"]: row["state"] for row in area["rows"]}, {DRAW: "waiting", OTHER: "waiting"})

    def test_open_work_that_only_moves_calls_is_not_waiting(self):
        for target in (OTHER, METAL):
            area = graphics({DRAW: call("A") * 3}, [change(1, {DRAW: (call("A") * 3, ""), target: ("", call("A") * 3)})])
            self.assertEqual(area["waiting"], 0)
            self.assertEqual(area["rows"][0]["state"], "original")

    def test_open_work_on_part_of_a_file_is_in_progress(self):
        area = graphics({DRAW: call("A") * 2}, [change(9, {DRAW: (call("A") * 2, call("A"))})])
        row = area["rows"][0]
        self.assertEqual((row["state"], row["prs"], area["waiting"]), ("progress", [9], 1))


class ShaderTests(unittest.TestCase):
    def test_only_listed_operations_are_counted_and_later_ones_are_named_apart(self):
        area = shaders({MSL: 'case IrOpcode::Add: return Define("+");\ncase IrOpcode::GetExec: return Define("e");\n'})
        self.assertEqual((area["converted"], area["total"], area["later"]), (1, 3, ["GetExec"]))
        self.assertIn("not in this figure: 1.", area["note"])
        self.assertIn("at commit abc", area["means"])

    def test_the_list_names_its_commit_and_needs_no_spirv_source(self):
        commit, names = fork_progress.operation_list()
        self.assertRegex(commit, "^[0-9a-f]{11}$")
        self.assertEqual(len(names), 415)
        self.assertEqual(fork_progress.operation_list(Path("missing.txt")), (None, set()))

    def test_adding_msl_code_without_an_operation_does_not_raise_the_share(self):
        text = 'case IrOpcode::Add: return Define("+");\n'
        more = text + "int helper();\n" * 900 + "case IrOpcode::Swap:\ncase IrOpcode::Min: return true;\ncase IrOpcode::Min: throw MslNotYet();\n"
        self.assertEqual(shaders({MSL: more})["converted"], shaders({MSL: text})["converted"])

    def test_open_work_shows_the_operations_it_adds_once(self):
        added = 'case IrOpcode::Min: return Define("min");\n'
        area = shaders({MSL: ""}, [change(4, {MSL: ("", added)}), change(5, {MSL: ("", added)})])
        self.assertEqual((area["converted"], area["waiting"], area["waiting_from"]), (0, 1, "#4 #5"))

    def test_a_missing_list_or_source_is_unavailable(self):
        self.assertIsNotNone(shaders({DRAW: ""})["problem"])
        directory, root = tree({MSL: ""})
        with directory:
            self.assertIsNotNone(fork_progress.shaders(root, None, (None, set()))["problem"])

    def test_a_refusal_counts_once_and_its_class_does_not(self):
        text = 'explicit MslNotYet(const std::string& r) {}\nthrow MslNotYet("a (b");\nthrow MslNotYet("a (b");\nthrow MslNotYet(Name(x) +\n    " \\" kind");\ncatch (const MslNotYet& e) {}\n'
        area = shaders({MSL: text})
        self.assertEqual(area["refusals"], ['"a (b"', 'Name(x) + " \\" kind"'])
        self.assertIn(" 2 kinds of refusal are left", area["note"])

    def test_refusals_change_no_share_and_none_are_named_when_none_are_left(self):
        text = 'case IrOpcode::Add: return Define("+");\n'
        without, refusing = shaders({MSL: text}), shaders({MSL: text + 'throw MslNotYet("a");'})
        self.assertEqual((without["converted"], without["total"]), (refusing["converted"], refusing["total"]))
        self.assertNotIn("refusal", without["note"])

    def test_the_default_route_is_read_from_the_code(self):
        directory, root = tree({DEVICE: DEFAULT, RECOMPILER: GATE})
        with directory:
            area = fork_progress.shader_default(root)
        self.assertEqual((area["converted"], area["total"], area["problem"]), (1, 3, None))
        self.assertEqual([("APS5_SHADER_BACKEND" in row["detail"]) for row in area["rows"]], [True, False, False])

    def test_each_stage_with_an_msl_route_is_named(self):
        directory, root = tree({DEVICE: DEFAULT, RECOMPILER: GATE.replace(": nullptr", ": stage == ShaderStage::Vertex ? \"vertex\" : stage == ShaderStage::Fragment ? \"pixel\" : nullptr")})
        with directory:
            area = fork_progress.shader_default(root)
        self.assertEqual((area["converted"], [("APS5_SHADER_BACKEND" in row["detail"]) for row in area["rows"]]), (3, [True, True, True]))

    def test_a_spirv_default_counts_nothing_as_converted(self):
        directory, root = tree({DEVICE: DEFAULT.replace('? "msl"', '? "spirv"'), RECOMPILER: GATE})
        with directory:
            area = fork_progress.shader_default(root)
        self.assertEqual((area["converted"], area["total"], area["problem"]), (0, 3, None))

    def test_a_changed_default_is_unavailable_instead_of_a_guess(self):
        for files in ({DEVICE: DEFAULT.replace("backend == nullptr ||", "backend != nullptr &&"), RECOMPILER: GATE}, {DEVICE: DEFAULT}, {}):
            directory, root = tree(files)
            with directory:
                area = fork_progress.shader_default(root)
            self.assertIsNotNone(area["problem"])
            self.assertIsNone(area["total"])


class PlatformTests(unittest.TestCase):
    SOURCE = "core/libs/prx/libc/src/a.cpp"
    LINUX = "#ifdef __linux__\nx\ny\n#endif\n"

    def test_conditioned_lines_follow_branches_and_negation(self):
        text = "\n".join([
            "#if defined(__linux__)", "a", "b", "#else", "c", "#endif",
            "#ifndef __x86_64__", "d", "#else", "e", "f", "#endif",
            "#ifdef __aarch64__", "#if 1", "g", "#endif", "#elif defined(__x86_64__)", "h", "#endif",
            "#ifdef _WIN32", "i", "#endif", "j",
        ])
        self.assertEqual(fork_progress.conditioned_lines(text), {"linux": 2, "x86_64": 3, "windows": 1, "arm64": 1})

    def test_the_share_is_what_is_gone_and_arm64_code_does_not_raise_it(self):
        plain = platform({self.SOURCE: self.LINUX})
        more = platform({self.SOURCE: self.LINUX + "#ifdef __aarch64__\n" + "z\n" * 500 + "#endif\n"})
        self.assertEqual((plain["converted"], plain["total"]), (8, 10))
        self.assertEqual((more["converted"], more["total"]), (8, 10))
        self.assertIn("500 lines are for arm64 only", more["note"])

    def test_moving_lines_is_neither_progress_nor_waiting(self):
        other = "core/libs/prx/libkernel/src/b.cpp"
        self.assertEqual(platform({self.SOURCE: "", other: self.LINUX})["converted"], 8)
        area = platform({self.SOURCE: self.LINUX}, [change(1, {self.SOURCE: (self.LINUX, ""), other: ("", self.LINUX)})])
        self.assertEqual(area["waiting"], 0)

    def test_open_work_that_removes_lines_is_waiting(self):
        area = platform({self.SOURCE: self.LINUX}, [change(4, {self.SOURCE: (self.LINUX, "")})])
        self.assertEqual((area["waiting"], area["waiting_from"]), (2, "#4"))
        self.assertEqual({row["name"]: row["state"] for row in area["rows"]}["core/libs/prx/libc"], "waiting")


class NativeTests(unittest.TestCase):
    COUNTS = "Registered tests: ordinary 9 (known failures 3, could hang 0, window 1), GPU 7 (known failures 1, could hang 2, window 1)"
    LOG = "\n".join([
        "2026-12-23T03:00:00.1Z \x1b[36;1mctest --test-dir build -N | python3 tools/fork_progress.py --count-tests\x1b[0m",
        "2026-12-23T03:00:00.1Z " + COUNTS,
        "2026-12-23T03:00:00.1Z 80% tests passed, 1 tests failed out of 5",
        "2026-12-23T03:00:00.1Z The following tests did not run:",
        "2026-12-23T03:00:00.1Z \t  3 - guest_c (Skipped)",
        "2026-12-23T03:00:00.1Z The following tests FAILED:",
        "2026-12-23T03:00:00.1Z \t  4 - guest_d (Failed)",
        "2026-12-23T03:00:00.1Z 100% tests passed out of 3",
        "2026-12-23T03:00:00.1Z \t  8 - agc_two (Skipped)",
    ])
    NAMES = ["guest_a", "guest_b_1", "guest_b_2", "guest_c", "guest_d", "guest_e", "guest_f", "guest_g", "guest_window", "agc_one", "agc_two", "agc_three", "agc_known", "agc_hang_1", "agc_hang_2", "agc_window"]
    LIST = "# comment\nall guest_a fails\narm64 guest_b_.* fails\nmetal agc_known fails\nmetal agc_hang_.* Can hang an Apple GPU.\nvm guest_e slow\n"

    def run_of(self, log=None, **changed):
        runs = {"schedule": [{"databaseId": 1, "headSha": "a" * 40, "url": "u", "createdAt": "2026-12-22T03:41:00Z"}],
                "workflow_dispatch": [{"databaseId": 2, "headSha": "b" * 40, "url": "u", "createdAt": "2026-12-22T20:00:00Z"}]}

        def gh(*args):
            if args[:2] == ("run", "list"):
                return json.dumps(runs[args[args.index("--event") + 1]])
            if args[:2] == ("run", "view"):
                return json.dumps({"jobs": [{"name": fork_progress.ARM64_JOB, "conclusion": changed.get("conclusion", "success"), "databaseId": 9}]})
            if "--allow-escape-sequences" in args and changed.get("old_gh"):
                raise subprocess.CalledProcessError(1, "gh")
            return self.LOG if log is None else log
        with mock.patch.object(fork_progress, "gh", gh):
            return fork_progress.full_test_run("o/r")

    def areas(self, log=None):
        run, problem = self.run_of(log)
        return [fork_progress.native_tests(run, problem, kind) for kind in ("ordinary", "gpu")]

    def listing(self):
        return "Test project /build\n" + "".join("  Test " + "#{}: ".format(index).rjust(8) + name + "\n" for index, name in enumerate(self.NAMES)) + "\nTotal Tests: " + str(len(self.NAMES)) + "\n"

    def test_the_job_counts_every_registered_test_once(self):
        directory, root = tree({WORKFLOW: "env:\n  GPU_TESTS: '^(agc_)'\n  WINDOW_TESTS: '^(guest_window$|agc_window)'\n", KNOWN: self.LIST})
        output = io.StringIO()
        with directory, mock.patch("sys.stdin", io.StringIO(self.listing())), contextlib.redirect_stdout(output):
            self.assertEqual(fork_progress.main(["--count-tests", "--root", str(root)]), 0)
        self.assertEqual(output.getvalue(), self.COUNTS + "\n")

    def test_the_newest_full_run_gives_both_summaries(self):
        for old_gh in (False, True):
            run, problem = self.run_of(old_gh=old_gh)
            self.assertIsNone(problem)
            self.assertEqual(run["commit"], "b" * 40)
            self.assertEqual(run["ordinary"], {"ran": 5, "failed": 1, "skipped": 1})
            self.assertEqual(run["gpu"], {"ran": 3, "failed": 0, "skipped": 1})

    def test_every_registered_test_is_passed_failed_left_out_or_skipped(self):
        ordinary, gpu = self.areas()
        self.assertEqual((ordinary["converted"], ordinary["total"], ordinary["problem"]), (3, 9, None))
        self.assertEqual((gpu["converted"], gpu["total"], gpu["problem"]), (2, 7, None))
        for area in (ordinary, gpu):
            self.assertEqual(sum(int(row["detail"].split()[0]) for row in area["rows"]), area["total"])

    def test_window_tests_that_ran_are_a_figure_of_their_own_and_count_once(self):
        def measured(log):
            run, problem = self.run_of(log)
            return [fork_progress.native_tests(run, problem, kind) for kind in ("ordinary", "gpu", "window")]
        areas = measured(self.LOG + "\n2026-12-23T03:00:00.1Z 50% tests passed, 1 tests failed out of 2\n")
        self.assertEqual([(area["converted"], area["total"], area["problem"]) for area in areas], [(3, 8, None), (2, 6, None), (1, 2, None)])
        self.assertEqual(sum(area["total"] for area in areas), len(self.NAMES))
        window = measured(self.LOG)[2]
        self.assertIsNone(window["total"])
        self.assertIn("did not run these tests", window["problem"])

    def test_without_the_count_of_tests_there_is_no_share(self):
        area = self.areas(self.LOG.replace("Registered tests:", "Other:"))[0]
        self.assertIsNone(area["total"])
        self.assertIn("3 tests pass", area["problem"])
        self.assertIn("did not print how many tests", area["problem"])

    def test_counts_that_do_not_add_up_give_no_share(self):
        ordinary, gpu = self.areas(self.LOG.replace("ordinary 9", "ordinary 10"))
        self.assertIsNone(ordinary["total"])
        self.assertIn("do not add up", ordinary["problem"])
        self.assertIsNone(gpu["problem"])

    def test_a_run_without_both_summaries_is_unavailable(self):
        for log in ("", "100% tests passed out of 3\n"):
            run, problem = self.run_of(log)
            self.assertIsNone(run)
            self.assertIn("no daily or manual run", problem)
        self.assertIsNone(self.run_of(conclusion="cancelled")[0])

    def test_unreadable_runs_say_so(self):
        with mock.patch.object(fork_progress, "gh", side_effect=subprocess.CalledProcessError(1, "gh")):
            self.assertIn("could not be read", fork_progress.full_test_run("o/r")[1])
            self.assertIn("could not be read", fork_progress.translator_run(Path("."), "o/r")[1])
            self.assertIsNone(fork_progress.open_heads("o/r"))
            self.assertIsNone(fork_progress.latest_steps("o/r"))

    def test_libraries_are_built_only_when_the_job_exists(self):
        library = {"core/libs/prx/libc/CMakeLists.txt": "", "core/libs/prx/readme/readme.txt": ""}
        directory, root = tree({**library, WORKFLOW: "    name: " + fork_progress.ARM64_JOB + "\n"})
        with directory:
            area = fork_progress.native(root)
        self.assertEqual((area["converted"], area["total"], area["problem"]), (1, 1, None))
        directory, root = tree(library)
        with directory:
            self.assertIsNotNone(fork_progress.native(root)["problem"])


class TranslatorTests(unittest.TestCase):
    def run_of(self, log, runs=None, changed=False):
        seen = []

        def gh(*args):
            seen.append(args[-1])
            if "/runs?" in args[-1]:
                return json.dumps({"workflow_runs": runs or [{"id": 1, "event": "push", "conclusion": "cancelled", "head_sha": "a" * 40}, {"id": 2, "event": "push", "conclusion": "success", "head_sha": "b" * 40}]})
            if args[-1].endswith("/jobs"):
                return json.dumps({"jobs": [{"name": fork_progress.FEX_JOB, "conclusion": "success", "id": 3}]})
            return log
        with mock.patch.object(fork_progress, "gh", gh), mock.patch.object(fork_progress, "translator_changed", return_value=changed):
            return fork_progress.translator_run(Path("."), "o/r"), seen

    def test_the_count_comes_from_mains_last_finished_run(self):
        (run, problem), seen = self.run_of("2026-12-23T01:12:16.4Z FEX asm: 12/20\n2026-12-23T01:12:16.4Z FEX asm: 1345/1390\n2026-12-23T01:12:16.4Z Native fixtures: 48/49\n")
        self.assertIn("branch=main", seen[0])
        self.assertEqual((run["fex"], run["fixtures"], run["commit"], problem), ((1345, 1390), (48, 49), "b" * 11, None))
        fex, fixtures = fork_progress.translator(run, problem)
        self.assertEqual((fex["converted"], fex["total"], fixtures["converted"], fixtures["total"]), (1345, 1390, 48, 49))

    def test_missing_results_are_unavailable(self):
        (run, problem), _ = self.run_of("nothing")
        self.assertIsNone(run)
        for area in fork_progress.translator(run, problem):
            self.assertIsNone(area["total"])
            self.assertTrue(area["problem"])
        fixtures = fork_progress.translator({"fex": (1, 2), "fixtures": None, "commit": "c"}, None)[1]
        self.assertIn("does not run these programs yet", fixtures["problem"])

    def test_a_run_of_an_older_translator_is_unavailable(self):
        (run, problem), _ = self.run_of("FEX asm: 1243/1390\n", changed=True)
        self.assertIsNone(run)
        self.assertIn("has changed since", problem)
        with Repository() as repository:
            first = repository.commit({"tools/translator/a.cpp": "a"})
            repository.commit({"other": "b"})
            self.assertFalse(fork_progress.translator_changed(repository.root, first))
            repository.commit({"tools/translator/a.cpp": "b"})
            self.assertTrue(fork_progress.translator_changed(repository.root, first))
            self.assertTrue(fork_progress.translator_changed(repository.root, "0" * 40))

    def test_no_run_of_a_pull_request_counts(self):
        (run, _), _ = self.run_of("FEX asm: 1/1\n", [{"id": 1, "event": "pull_request", "conclusion": "success", "head_sha": "a" * 40}])
        self.assertIsNone(run)


class OpenWorkTests(unittest.TestCase):
    def test_heads_are_open_pull_requests_only(self):
        with mock.patch.object(fork_progress, "gh", return_value='[{"number": 7, "headRefOid": "a"}]') as gh:
            self.assertEqual(fork_progress.open_heads("o/r"), [{"label": 7, "sha": "a"}])
        self.assertEqual(gh.call_count, 1)

    def test_each_head_is_read_against_where_it_left_main(self):
        with Repository() as repository:
            repository.commit({DRAW: call("A") * 2, OTHER: call("A")})
            repository.run("checkout", "-q", "-b", "work")
            head = repository.commit({DRAW: call("A"), OTHER: None, METAL: "x\n", "core/libs/prx/libc/tests/T.cpp": "x\n"})
            repository.run("checkout", "-q", "main")
            repository.commit({"README": "main moved on\n"})
            changes, unread = fork_progress.pending_changes(repository.root, [{"label": 5, "sha": head}, {"label": 6, "sha": "0" * 40}], remote="none")
        self.assertEqual(unread, [6])
        self.assertEqual([(c["label"], c["sha"]) for c in changes], [(5, head)])
        self.assertEqual(changes[0]["files"], {Path(DRAW): (call("A") * 2, call("A")), Path(OTHER): (call("A"), ""), Path(METAL): ("", "x\n")})
        self.assertEqual(fork_progress.pending_changes(Path("."), None), (None, []))

    def test_a_page_built_from_an_older_main_gives_no_credit_for_mains_own_work(self):
        with Repository() as origin, tempfile.TemporaryDirectory() as clone:
            origin.commit({DRAW: call("A") * 2})
            subprocess.run(["git", "clone", "-q", str(origin.root), clone], check=True, capture_output=True)
            origin.commit({DRAW: call("A")})
            origin.run("checkout", "-q", "-b", "work")
            head = origin.commit({OTHER: "x\n"})
            origin.run("checkout", "-q", "main")
            origin.run("config", "uploadpack.allowAnySHA1InWant", "true")
            changes, unread = fork_progress.pending_changes(Path(clone), [{"label": 5, "sha": head}])
        self.assertEqual(unread, [])
        self.assertEqual(changes[0]["files"], {Path(OTHER): ("", "x\n")})

    def test_a_file_that_cannot_be_read_is_not_taken_as_removed(self):
        real = fork_progress.git
        with Repository() as repository:
            repository.commit({DRAW: call("A")})
            repository.run("checkout", "-q", "-b", "work")
            head = repository.commit({DRAW: call("A") * 2})
            repository.run("checkout", "-q", "main")
            with mock.patch.object(fork_progress, "git", lambda root, *args: None if args[0] == "show" and args[1].startswith(head) else real(root, *args)):
                self.assertEqual(fork_progress.pending_changes(repository.root, [{"label": 5, "sha": head}], remote="none"), ([], [5]))

    def test_only_the_top_of_a_stack_is_measured(self):
        with Repository() as repository:
            shas = [repository.commit({name: name}) for name in ("a", "b", "c")]
            repository.run("checkout", "-q", "-b", "side", shas[0])
            shas.append(repository.commit({"d": "d"}))
            changes = [{"label": label, "sha": sha} for label, sha in zip((2, 3, 4), shas[1:])] + [{"label": 5}]
            self.assertEqual([c["label"] for c in fork_progress.highest(repository.root, changes)], [3, 4, 5])


class PageTests(unittest.TestCase):
    AREA = {"title": "Graphics", "means": "m", "note": "n", "command": "c", "unit": "calls removed", "problem": None,
            "converted": 25, "total": 100, "waiting": 90, "waiting_from": "#7", "uses_open_work": True, "rows": []}

    def test_mains_share_and_open_work_are_drawn_apart(self):
        html = fork_progress.render([self.AREA], [], [])
        self.assertIn('<strong>Graphics</strong> 25.0% <span class="muted">(25 of 100 calls removed on main)</span>', html)
        self.assertIn(fork_progress.state_cell("waiting") + " +75.0%", html)
        self.assertIn('class="b-direct" style="width:25.00%"', html)
        self.assertIn('class="b-waiting" style="width:75.00%"', html)
        self.assertNotIn('class="b-original"', html)

    def test_unreadable_figures_say_so_and_are_never_zero(self):
        html = fork_progress.render([dict(self.AREA, converted=0, total=None, problem="the runs could not be read")], None, None)
        self.assertIn("<strong>Graphics</strong> not available: the runs could not be read.", html)
        self.assertNotIn("0.0%", html)
        self.assertNotIn('class="bar"', html)
        self.assertIn("The open pull requests could not be read", html)
        self.assertIn("the merged pull requests could not be read", html)

    def test_pull_requests_that_were_not_read_are_named(self):
        html = fork_progress.render([self.AREA], [], [{"label": 1}], [8])
        self.assertIn("Could not be read, so missing here: #8.", html)

    def test_only_a_finished_goal_reads_100_percent(self):
        self.assertEqual([fork_progress.percent(value) for value in (0, 0.0004, 0.15586, 0.9999, 1)], ["0.0%", "under 0.1%", "15.6%", "99.9%", "100.0%"])

    def test_every_figure_says_what_it_means_and_there_is_no_total(self):
        directory, root = tree({DRAW: call("A")})
        with directory:
            areas = fork_progress.measure(root)
        html = fork_progress.render(areas, [{"number": 5, "title": "feat: a <b>", "mergedAt": "2026-12-20T10:00:00Z"}], [])
        self.assertEqual(len(areas), 10)
        for area in areas:
            self.assertTrue(area["means"])
            self.assertIn(fork_progress.escape(area["means"]), html)
        self.assertIn("so there is no total", html)
        self.assertIn("without Rosetta or MoltenVK", html)
        self.assertIn('2026-12-20 &nbsp; <a href="https://github.com/hedibravofox/AnyPS5-ARM-native/pull/5">#5</a> feat: a &lt;b&gt;', html)
        self.assertIn("https://github.com/FEX-Emu/FEX", html)
        self.assertEqual([html.count("<strong>" + fork_progress.escape(area["title"]) + "</strong>") for area in areas], [1] * len(areas))

    def test_the_path_lists_every_step_in_order_with_its_own_figures(self):
        directory, root = tree({DRAW: call("A")})
        with directory:
            areas = fork_progress.measure(root)
        html = fork_progress.render(areas, [], [])
        headings = [html.index("<h3>" + fork_progress.escape(heading) + "</h3>") for heading, _, _ in fork_progress.STEPS]
        self.assertEqual(headings, sorted(headings))
        edges = headings + [html.index("<h2>The base: native arm64</h2>")]
        base = html[edges[-1]:html.index("<details>")]
        for (_, _, prefix), start, end in zip(fork_progress.STEPS, edges, edges[1:]):
            own = [area["title"] for area in areas if prefix and area["title"].startswith(prefix)]
            self.assertEqual([area["title"] for area in areas if "<strong>" + fork_progress.escape(area["title"]) + "</strong>" in html[start:end]], own)
            self.assertEqual("There is no figure for this step." in html[start:end], not own)
            for title in own:
                self.assertNotIn(fork_progress.escape(title), base)

    def test_the_page_names_no_single_item_and_links_the_full_list(self):
        html = fork_progress.render([dict(self.AREA, rows=[{"name": "libSceOne", "state": "direct", "detail": "d", "prs": []}])], [], [])
        self.assertNotIn("libSceOne", html)
        self.assertIn('href="fork-progress.json"', html)


if __name__ == "__main__":
    unittest.main()
