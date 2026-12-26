from pathlib import Path
import contextlib
import io
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_native_title as tool


def elf(body, dynamic=b""):
    count = 2 if dynamic else 1
    start = 64 + 56 * count
    data = bytearray(start) + dynamic + body
    data[:4] = tool.ELF_MAGIC
    struct.pack_into("<Q", data, 32, 64)
    struct.pack_into("<H", data, 56, count)
    struct.pack_into("<IIQQQQQQ", data, 64, 1, 5, 0, 0x1000, 0x1000, len(data), len(data), 0x1000)
    if dynamic:
        struct.pack_into("<IIQQQQQQ", data, 120, 2, 6, start, 0x1000 + start, 0x1000 + start, len(dynamic), len(dynamic), 8)
    return data, 0x1000 + start + len(dynamic)


class FindModules(unittest.TestCase):
    def test_takes_every_module_outside_fakelib_and_sce_sys(self):
        with tempfile.TemporaryDirectory() as scratch:
            dump = Path(scratch)
            for name in ("eboot.bin", "libfmod.prx", "sce_module/libc.prx", "Media/Modules/Game.prx", "Media/Plugins/Share.SPRX", "fakelib/libSceAgc.prx",
                         "Media/FakeLib/libSceAmpr.prx", "sce_sys/about/right.sprx", "data/readme.txt", ".AnyPS5/libs/libc.prx", "sce_module/._libc.prx"):
                (dump / name).parent.mkdir(parents=True, exist_ok=True)
                (dump / name).write_bytes(b"")
            found = [(str(path.relative_to(dump)), eboot) for path, eboot in tool.find_modules(dump)]
        self.assertEqual(found, [("eboot.bin", True), ("libfmod.prx", False), ("Media/Modules/Game.prx", False), ("Media/Plugins/Share.SPRX", False), ("sce_module/libc.prx", False)])

    def test_refuses_a_dump_without_an_eboot(self):
        with tempfile.TemporaryDirectory() as scratch:
            with self.assertRaises(tool.Failure):
                tool.find_modules(Path(scratch))

    def test_names_fit_symbols_and_differ(self):
        paths = [Path("libcohtml.Prospero.prx"), Path("a/libc.prx"), Path("b/libc.prx"), Path("3d.prx"), Path("eboot.prx")]
        self.assertEqual(tool.module_names(paths), ["libcohtml_Prospero", "libc", "libc_2", "m3d", "eboot_2"])


class ModuleCopies(unittest.TestCase):
    def test_leaves_out_the_copies_the_launcher_leaves_out(self):
        cases = json.loads((Path(tool.__file__).parent / "macos/launcher/Tests/AnyPS5CoreTests/Fixtures/module-copies.json").read_text())
        self.assertTrue(cases)
        for case in cases:
            for modules in (case["modules"], case["modules"][::-1]):
                copies = {str(copy): str(used) for copy, used in tool.module_copies([Path(name) for name in modules]).items()}
                self.assertEqual(copies, case["copies"], modules)

    def test_prepare_lists_one_copy_and_names_the_other(self):
        with tempfile.TemporaryDirectory() as scratch:
            dump, work = Path(scratch) / "dump", Path(scratch) / "work"
            files = {"eboot.bin": b"eboot", "again/eboot.bin": b"eboot", "again/libc.prx": b"copy", "sce_module/libc.prx": b"used"}
            for name, body in files.items():
                (dump / name).parent.mkdir(parents=True, exist_ok=True)
                (dump / name).write_bytes(elf(body)[0])
            printed = io.StringIO()
            with mock.patch.object(tool, "title_id_of", return_value="PPSA00001"), contextlib.redirect_stdout(printed):
                self.assertEqual(tool.prepare(mock.Mock(dump=dump, work=work, patches=Path(scratch))), 0)
            title = json.loads((work / "title.json").read_text())
            self.assertEqual([module["source"] for module in title["modules"]], ["eboot.bin", "sce_module/libc.prx"])
            self.assertTrue((work / "inputs" / "libc.elf").read_bytes().endswith(b"used"))
        self.assertIn("left out: again/libc.prx, a copy of sce_module/libc.prx\n", printed.getvalue())


class PatchElf(unittest.TestCase):
    def title(self, original):
        return {"imageBase": "0x400000", "patches": [{"name": "p", "edits": [{"address": hex(0x400000 + self.address), "original": original, "replacement": "9090"}]}]}

    def setUp(self):
        self.data, self.address = elf(bytes.fromhex("0f84aabb"))

    def test_applies_once_and_then_reports_it(self):
        self.assertEqual(tool.patch_elf(self.data, self.title("0f84")), [("p", "applied")])
        self.assertEqual(bytes(self.data[-4:]), bytes.fromhex("9090aabb"))
        self.assertEqual(tool.patch_elf(self.data, self.title("0f84")), [("p", "already applied")])

    def test_leaves_another_build_alone(self):
        before = bytes(self.data)
        state = tool.patch_elf(self.data, self.title("ffff"))[0][1]
        self.assertTrue(state.startswith("skipped"))
        self.assertEqual(bytes(self.data), before)

    def test_no_patches_for_an_unknown_title(self):
        self.assertEqual(tool.patch_elf(self.data, {}), [])


class Imports(unittest.TestCase):
    def test_reads_the_library_each_nid_is_imported_from(self):
        strings = b"\0libkernel\0libScePad\0"
        probe, address = elf(b"", bytes(48))
        dynamic = struct.pack("<qQqQqQ", 5, address, 0x61000049, 1 << 48 | 1, 0x61000049, 2 << 48 | 11)
        data, _ = elf(strings + b"AAAAAAAAAAA#B#C\0BBBBBBBBBBB#C#D\0CCCCCCCCCCC#Z#D\0", dynamic)
        self.assertEqual(dict(tool.import_libraries(data)), {"AAAAAAAAAAA": {"libkernel"}, "BBBBBBBBBBB": {"libScePad"}})

    def test_reads_the_libraries_a_module_exports(self):
        probe, address = elf(b"", bytes(48))
        dynamic = struct.pack("<qQqQqQ", 5, address, 0x61000047, 3 << 48 | 1, 0x61000049, 1 << 48 | 6)
        self.assertEqual(tool.exported_libraries(elf(b"\0libc\0libkernel\0", dynamic)[0]), {"libc"})

    def test_a_file_without_a_dynamic_segment_imports_nothing(self):
        self.assertEqual(tool.import_libraries(elf(b"x")[0]), {})


def guest(symbols, relocations=(), exports=(), imports=()):
    """A guest ELF with the given (name, info, section, value) symbols and (address, type, symbol, addend) relocations."""
    strings, names = bytearray(b"\0"), {}
    for name in [*exports, *imports, *(symbol[0] for symbol in symbols)]:
        names[name] = len(strings)
        strings += name.encode() + b"\0"
    entries = 7 + len(exports) + len(imports)
    _, address = elf(b"", bytes(16 * entries))
    table = struct.pack("<IBBHQQ", 0, 0, 0, 0, 0, 0) + b"".join(struct.pack("<IBBHQQ", names[name], info, 0, section, value, 0) for name, info, section, value in symbols)
    slots = b"".join(struct.pack("<QIIq", *relocation) for relocation in relocations)
    tags = [(6, address), (0x6100003F, len(table)), (7, address + len(table)), (8, len(slots)), (5, address + len(table) + len(slots)),
            *((0x61000047, number << 48 | names[name]) for number, name in enumerate(exports)), *((0x61000049, number << 48 | names[name]) for number, name in enumerate(imports)), (0, 0), (0, 0)]
    return bytes(elf(table + slots + strings, b"".join(struct.pack("<qQ", *tag) for tag in tags))[0])


class ProgramImports(unittest.TestCase):
    PROGRAM = guest([("AAAAAAAAAAA#A#A", 0x12, 1, 0x1100), ("BBBBBBBBBBB#A#A", 0x11, 2, 0x1200), ("CCCCCCCCCCC#A#A", 0x16, 3, 0x10), ("DDDDDDDDDDD#A#A", 0x02, 1, 0x1300)], exports=["Game"])

    def bound(self, symbols, relocations, imports=("Game", "libc"), unprovided=()):
        return tool.program_imports(self.PROGRAM, {"m": guest(symbols, relocations, imports=imports)}, set(unprovided))

    def test_binds_functions_and_data_the_module_names_the_program_for(self):
        found = self.bound([("AAAAAAAAAAA#A#A", 0x12, 0, 0), ("BBBBBBBBBBB#A#A", 0x11, 0, 0)], [(0x1500, 7, 1, 0), (0x1508, 1, 2, 16), (0x1510, 6, 1, 0)])
        self.assertEqual(found, [("m", 0x1500, 0x1100), ("m", 0x1508, 0x1210), ("m", 0x1510, 0x1100)])

    def test_leaves_a_name_imported_from_another_library(self):
        self.assertEqual(self.bound([("AAAAAAAAAAA#B#A", 0x12, 0, 0)], [(0x1500, 7, 1, 0)], unprovided=["_AAAAAAAAAAA"]), [])

    def test_leaves_a_name_the_module_defines_itself(self):
        self.assertEqual(self.bound([("AAAAAAAAAAA#A#A", 0x12, 1, 0x1400)], [(0x1500, 7, 1, 0)]), [])

    def test_leaves_thread_local_and_private_symbols_of_the_program(self):
        self.assertEqual(self.bound([("CCCCCCCCCCC#A#A", 0x16, 0, 0), ("DDDDDDDDDDD#A#A", 0x12, 0, 0)], [(0x1500, 7, 1, 0), (0x1508, 7, 2, 0)]), [])

    def test_a_name_without_a_library_binds_only_when_nothing_else_has_it(self):
        program, module = guest([("AAAAAAAAAAA", 0x12, 1, 0x1100)]), guest([("AAAAAAAAAAA", 0x12, 0, 0)], [(0x1500, 7, 1, 0)])
        self.assertEqual(tool.program_imports(program, {"m": module}, set()), [])
        self.assertEqual(tool.program_imports(program, {"m": module}, {"_AAAAAAAAAAA"}), [("m", 0x1500, 0x1100)])

    def test_a_program_without_imports_from_modules_gets_no_table(self):
        self.assertEqual(tool.program_import_table([]), "")


class Providers(unittest.TestCase):
    def test_binds_to_the_named_library_through_a_thunk_when_an_earlier_one_exports_the_name(self):
        first, second, unused = Path("libA.prx"), Path("libB.prx"), Path("libC.prx")
        exported = {first: {"_AAAAAAAAAAA", "_BBBBBBBBBBB"}, second: {"_BBBBBBBBBBB"}, unused: set()}
        expected = {"AAAAAAAAAAA": {"libA"}, "BBBBBBBBBBB": {"libB"}}
        providers, remaining, thunks = tool.choose_providers({"_AAAAAAAAAAA", "_BBBBBBBBBBB", "_CCCCCCCCCCC"}, exported, expected)
        self.assertEqual(providers, [first, second])
        self.assertEqual(remaining, {"_CCCCCCCCCCC"})
        self.assertEqual(thunks, {"_BBBBBBBBBBB": "libB"})

    def test_a_name_under_a_library_the_host_lacks_binds_to_whoever_exports_it(self):
        providers, remaining, thunks = tool.choose_providers({"_AAAAAAAAAAA"}, {Path("libkernel.prx"): {"_AAAAAAAAAAA"}}, {"AAAAAAAAAAA": {"libScePosix"}})
        self.assertEqual((providers, remaining, thunks), ([Path("libkernel.prx")], set(), {}))


class Duplicates(unittest.TestCase):
    def test_the_first_module_keeps_a_name_nobody_imports(self):
        hidden = tool.duplicate_exports({"b": {"_AAAAAAAAAAA", "_BBBBBBBBBBB"}, "a": {"_AAAAAAAAAAA"}, "c": {"_AAAAAAAAAAA"}}, {}, {})
        self.assertEqual(dict(hidden), {"b": {"_AAAAAAAAAAA"}, "c": {"_AAAAAAAAAAA"}})

    def test_the_module_an_importer_names_keeps_the_name(self):
        hidden = tool.duplicate_exports({"a": {"_AAAAAAAAAAA"}, "b": {"_AAAAAAAAAAA"}}, {"a": {"libA"}, "b": {"libB"}}, {"AAAAAAAAAAA": {"libB"}})
        self.assertEqual(dict(hidden), {"a": {"_AAAAAAAAAAA"}})

    def test_refuses_importers_that_name_two_modules(self):
        with self.assertRaises(tool.Failure):
            tool.duplicate_exports({"a": {"_AAAAAAAAAAA"}, "b": {"_AAAAAAAAAAA"}}, {"a": {"libA"}, "b": {"libB"}}, {"AAAAAAAAAAA": {"libA", "libB"}})


class Work(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.work = Path(self.scratch.name)
        (self.work / "objects").mkdir()
        (self.work / "title.json").write_text(json.dumps({"titleId": "X", "modules": [{"name": "eboot", "elf": "eboot.elf"}, {"name": "libc", "elf": "libc.elf"}, {"name": "Game", "elf": "Game.elf"}]}))

    def tearDown(self):
        self.scratch.cleanup()

    def touch(self, *names):
        for name in names:
            (self.work / "objects" / name).write_bytes(b"")

    def split(self, shards, **modules):
        return {"shards": shards, "modules": {"libc": 1, "Game": 1, **modules}}

    def test_one_job_per_module_and_shard_after_the_discovery(self):
        jobs = tool.translation_jobs(self.work, self.split(3))
        self.assertEqual(list(jobs), ["discovery", "libc", "Game", "shard0", "shard1", "shard2"])
        self.assertEqual(jobs["Game"][1], {"APS5_TRANSLATOR_MODULE": "Game"})
        self.assertEqual(jobs["shard1"][1]["APS5_TRANSLATOR_SHARD"], "1/3")

    def test_a_large_module_has_its_own_discovery_and_shards(self):
        jobs = tool.translation_jobs(self.work, self.split(1, Game=2))
        self.assertEqual(list(jobs), ["Game-discovery", "discovery", "libc", "Game-shard0", "Game-shard1", "shard0"])
        self.assertEqual(jobs["Game-discovery"][1], {"APS5_TRANSLATOR_MODULE": "Game"})
        self.assertEqual(jobs["Game-shard1"][1], {"APS5_TRANSLATOR_MODULE": "Game", "APS5_TRANSLATOR_SHARD": "1/2",
                                                  "APS5_TRANSLATOR_DISCOVERY": str(self.work / "objects" / "Game-discovery.bin")})

    def test_a_large_module_translated_whole_stays_whole(self):
        self.touch("Game.o")
        self.assertEqual(list(tool.translation_jobs(self.work, self.split(1, Game=2))), ["discovery", "libc", "Game", "shard0"])

    def test_continues_after_what_is_done(self):
        self.touch("discovery.bin", "Game-discovery.partial", "libc.o", "shard1.o", "shard2.partial")
        self.assertEqual(tool.pending_jobs(tool.translation_jobs(self.work, self.split(3, Game=2)), self.work / "objects"),
                         ["Game-discovery", "Game-shard0", "Game-shard1", "shard0", "shard2"])

    def test_missing_objects_from_the_recorded_split(self):
        (self.work / "translation.json").write_text(json.dumps(self.split(4, Game=3)))
        self.touch("shard0.o", "shard2.o", "libc.o", "Game-shard0.o", "Game-shard2.o")
        groups, missing = tool.shard_state(self.work)
        self.assertEqual({name: [path.name for path in paths] for name, paths in groups.items()},
                         {"eboot": ["shard0.o", "shard2.o"], "libc": ["libc.o"], "Game": ["Game-shard0.o", "Game-shard2.o"]})
        self.assertEqual(missing, ["Game-shard1", "shard1", "shard3"])

    def test_a_record_without_modules_has_them_whole(self):
        (self.work / "translation.json").write_text(json.dumps({"shards": 1}))
        self.touch("shard0.o", "libc.o")
        self.assertEqual(tool.shard_state(self.work)[1], ["Game"])

    def test_missing_shards_without_a_record(self):
        self.touch("libc.o", "Game.o", "shard0.o", "shard2.o", "shard1.partial", "shard3.partial")
        self.assertEqual(tool.shard_state(self.work)[1], ["shard1", "shard3"])


class JobOrder(unittest.TestCase):
    CODE = 8 << 20
    PART = CODE // 2 * tool.MEMORY_PER_CODE_BYTE

    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.work = Path(self.scratch.name)
        for folder in ("objects", "inputs"):
            (self.work / folder).mkdir()
        (self.work / "title.json").write_text(json.dumps({"titleId": "X", "modules": [{"name": "eboot", "elf": "eboot.elf"}, {"name": "libc", "elf": "libc.elf"}]}))
        self.program("eboot.elf", self.CODE)
        self.program("libc.elf", 4096)
        self.jobs = tool.translation_jobs(self.work, {"shards": 2, "modules": {"libc": 1}})
        self.loads = tool.Loads(self.jobs)

    def tearDown(self):
        self.scratch.cleanup()

    def program(self, name, code):
        header = bytearray(64)
        header[:4] = b"\x7fELF"
        struct.pack_into("<Q", header, 32, 64)
        struct.pack_into("<H", header, 56, 1)
        (self.work / "inputs" / name).write_bytes(bytes(header) + struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, code, code, 0x4000))

    def discover(self, *sizes):
        data = struct.pack("<9Q", tool.DISCOVERY_MAGIC, 0, 0, 0, 0, 0, 0, len(sizes), sum(sizes))
        for entry, count in enumerate(sizes):
            data += struct.pack(f"<{count + 2}Q", entry, count, *range(count))
        (self.work / "objects" / "discovery.bin").write_bytes(data)

    def next(self, *running, memory=1 << 40):
        return tool.next_job([name for name in self.jobs if name not in running], running, self.loads, memory)

    def test_a_shard_waits_for_its_discovery(self):
        self.assertEqual(self.next(), "discovery")
        self.assertEqual(self.next("discovery"), "libc")
        self.assertIsNone(self.next("discovery", "libc"))

    def test_functions_belong_to_the_shard_the_translator_gives_them(self):
        self.discover(3, 3, 3, 3)
        self.assertEqual(tool.shard_functions(self.work / "objects" / "discovery.bin", 2), [[3, 3], [3, 3]])
        self.discover(1, 9, 2)
        self.assertEqual(tool.shard_functions(self.work / "objects" / "discovery.bin", 2), [[1, 9], [2]])
        self.discover()
        self.assertEqual(tool.shard_functions(self.work / "objects" / "discovery.bin", 2), [[], []])

    def test_the_shard_with_the_largest_function_starts_first(self):
        self.discover(*[10] * 1000, 10000)
        self.assertEqual(self.next("discovery"), "shard1")
        self.assertEqual(self.next("discovery", "shard1"), "shard0")

    def test_a_job_waits_for_memory_but_one_always_runs(self):
        self.discover(*[10] * 1000, 10000)
        peak = 10000 * tool.MEMORY_PER_LARGEST_INSTRUCTION
        self.jobs.pop("discovery")
        self.assertEqual(self.next(memory=1), "shard1")
        self.assertEqual(self.next("shard1", memory=2 * self.PART + peak), "shard0")
        self.assertEqual(self.next("shard1", memory=2 * self.PART + peak - 1), "libc")
        self.assertIsNone(self.next("shard1", memory=self.PART + peak))

    def test_the_format_is_the_translators(self):
        source = (tool.TOOLS / "translator" / "src" / "Lifter.cpp").read_text()
        self.assertIn(f"DiscoveryMagic = {tool.DISCOVERY_MAGIC:#x}ull", source)

    def test_a_file_that_is_no_discovery_is_refused(self):
        (self.work / "objects" / "discovery.bin").write_bytes(bytes(72))
        with self.assertRaises(tool.Failure):
            self.next()


class ModuleShards(unittest.TestCase):
    def program(self, *segments):
        header = bytearray(64)
        header[:4] = b"\x7fELF"
        struct.pack_into("<Q", header, 32, 64)
        struct.pack_into("<H", header, 56, len(segments))
        return bytes(header) + b"".join(struct.pack("<IIQQQQQQ", kind, flags, 0, 0, 0, size, size, 0x4000) for kind, flags, size in segments)

    def test_counts_only_loaded_code(self):
        unit = tool.MODULE_SHARD_CODE
        self.assertEqual(tool.module_shards(self.program((1, 5, unit), (1, 6, 40 * unit), (2, 5, 40 * unit))), 1)
        self.assertEqual(tool.module_shards(self.program((1, 5, unit + 1))), 2)
        self.assertEqual(tool.module_shards(self.program((1, 4, 0))), 1)


class EngineBuild(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.build = Path(self.scratch.name).resolve() / "build"
        self.libs = self.build / "core/libs/libs"
        self.libs.mkdir(parents=True)

    def tearDown(self):
        self.scratch.cleanup()

    def configure(self):
        for name in ("CMakeCache.txt", "build.ninja"):
            (self.build / name).write_text("")

    def test_is_the_folder_that_holds_the_libraries(self):
        self.configure()
        self.assertEqual(tool.engine_build(self.libs, None), self.build)

    def test_is_the_named_folder_for_copied_libraries(self):
        self.configure()
        self.assertEqual(tool.engine_build(Path(self.scratch.name), self.build), self.build)

    def test_refuses_libraries_without_their_build(self):
        with self.assertRaises(tool.Failure):
            tool.engine_build(self.libs, None)


class CallingTables(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.root = Path(self.scratch.name).resolve()
        self.addCleanup(self.scratch.cleanup)

    def main(self, *arguments):
        with mock.patch.object(sys, "argv", ["package_native_title.py", *map(str, arguments)]), contextlib.redirect_stderr(io.StringIO()) as errors:
            return tool.main(), errors.getvalue()

    def test_host_abi_reads_the_build_that_holds_the_libraries(self):
        libs = self.root / "build/core/libs/libs"
        libs.mkdir(parents=True)
        for name in ("CMakeCache.txt", "build.ninja"):
            (self.root / "build" / name).write_text("")
        with mock.patch.object(tool, "run") as run:
            self.assertEqual(self.main("host-abi", "--libs", libs, "--jobs", "2", self.root / "out/host_abi.c")[0], 0)
        command = [str(part) for part in run.call_args.args]
        self.assertEqual(command[2:], [str(self.root / "out/host_abi.c"), "--build", str(self.root / "build"), "--report", str(self.root / "out/host_abi.txt"), "--jobs", "2"])

    def test_link_with_tables_asks_for_no_build(self):
        work = self.root / "work"
        (work / "objects").mkdir(parents=True)
        (work / "objects/shard0.o").write_text("")
        (work / "title.json").write_text(json.dumps({"modules": [{"name": "eboot", "elf": "eboot.elf"}]}))
        (work / "translation.json").write_text(json.dumps({"shards": 1, "modules": {}}))
        common = ("link", "--work", work, "--libs", self.root, "--translator", self.root)
        code, errors = self.main(*common, "--host-abi", self.root / "absent.c")
        self.assertEqual((code, "no calling tables" in errors), (1, True))
        self.assertIn("is no engine build", self.main(*common)[1])
        tables = self.root / "host_abi.c"
        tables.write_text("")
        with mock.patch.object(tool, "engine_build") as build, self.assertRaises(FileNotFoundError):
            self.main(*common, "--host-abi", tables)
        build.assert_not_called()


class ShippedScripts(unittest.TestCase):
    def test_the_engine_folder_s_scripts_start_outside_the_repository(self):
        repository = Path(__file__).resolve().parents[2]
        layout = (repository / "tools/macos/toolkit_layout.sh").read_text(encoding="utf-8")
        copies = re.findall(r'^    cp ((?:"\$_tk_root/tools/[^"]+\.py" )+)"\$_tk_out/(scripts/[^"]*)"$', layout, re.M)
        self.assertEqual(len(copies), 3)
        with tempfile.TemporaryDirectory() as scratch:
            for sources, folder in copies:
                target = Path(scratch) / folder
                target.mkdir(parents=True, exist_ok=True)
                for source in re.findall(r"\$_tk_root/([^\"]+)", sources):
                    shutil.copy2(repository / source, target)
            script = Path(scratch) / "scripts/package_native_title.py"
            listing = subprocess.run([sys.executable, "-B", script, "--help"], capture_output=True, text=True, timeout=60)
            self.assertEqual(listing.returncode, 0, listing.stderr)
            empty = Path(scratch) / "empty"
            empty.mkdir()
            refused = subprocess.run([sys.executable, "-B", script, "prepare", "--dump", empty, "--work", Path(scratch) / "work", "--patches", empty], capture_output=True, text=True, timeout=60)
            self.assertIn("no eboot.bin", refused.stderr)


class LoadedLibraries(unittest.TestCase):
    def test_leaves_out_the_library_s_own_name(self):
        listings = {"-L": "a.dylib:\n\t@rpath/a.3.dylib (compatibility version 3.0.0)\n\t@rpath/b.prx (compatibility version 0.0.0)\n", "-D": "a.dylib:\n@rpath/a.3.dylib\n"}
        with mock.patch.object(tool, "output", side_effect=lambda *command: listings[command[3]]):
            self.assertEqual(tool.loaded_libraries(Path("a.dylib")), ["@rpath/b.prx"])

    def test_a_program_has_no_name_of_its_own(self):
        listings = {"-L": "eboot:\n\t@rpath/b.prx (compatibility version 0.0.0)\n", "-D": "eboot:\n"}
        with mock.patch.object(tool, "output", side_effect=lambda *command: listings[command[3]]):
            self.assertEqual(tool.loaded_libraries(Path("eboot")), ["@rpath/b.prx"])


class Names(unittest.TestCase):
    def test_reports_a_name_its_source_lacks(self):
        exports = {"eboot": set(), "libA.prx": {"_a", "_passed"}, "libB.prx": {"_b"}}
        forwards = {"eboot": set(), "libA.prx": {("_passed", "libB")}, "libB.prx": set()}
        imports = {"eboot": {("_a", "libA"), ("_b", "libA.prx"), ("_passed", "libA"), ("_printf", "libSystem.B.dylib")}, "libA.prx": set(), "libB.prx": set()}
        self.assertEqual(tool.missing_names(imports, exports, forwards), [("eboot", "_b", "libA.prx"), ("eboot", "_passed", "libA")])


if __name__ == "__main__":
    unittest.main()
