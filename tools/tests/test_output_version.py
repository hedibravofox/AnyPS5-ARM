import json
import os
import plistlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPOSITORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY / "tools" / "translator"))
import output_version as tool

SETTINGS = {"environment": {}, "jobs": {}}
TOOLS = {"llvm": "23.1.8 (Homebrew 23.1.8)", "compiler": "Apple clang version 21.0.0 (clang-2100.5.3.3)", "sdk": "27.3 (26C57)"}
A, B = "a" * 64, "b" * 64


class Folder(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.folder = Path(self.scratch.name).resolve()

    def tearDown(self):
        self.scratch.cleanup()

    def write(self, path, text=""):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path


class Inputs(Folder):
    def checkout(self, name, build, llvm="/opt/homebrew/Cellar/llvm/23.1.8", source="int main();"):
        root = self.folder / name
        self.write(root / "tools/translator/src/Main.cpp", source)
        self.write(root / "tools/translator/runtime/GuestState.hpp", "layout")
        self.write(root / "3rdparty/capstone/cs.c", "capstone")
        for file in tool.CMAKE_FILES:
            self.write(root / file, "cmake")
        (root / build).mkdir(parents=True, exist_ok=True)
        listed = [str(root / "tools/translator/src/Main.cpp"), str(root / "tools/translator/src/../runtime/GuestState.hpp"), str(root / "3rdparty/capstone/cs.c"),
                  f"{llvm}/include/llvm/IR/Module.h", "/Applications/Xcode.app/Contents/Developer/usr/include/stdio.h"]
        return root, root / build, listed

    def sum(self, root, build, listed, tools=TOOLS, settings=SETTINGS):
        return tool.checksum(root, tool.repository_files(root, build, listed) | set(tool.CMAKE_FILES), tools, settings)

    def test_paths_do_not_count(self):
        here = self.sum(*self.checkout("Users/someone/checkout", "../../elsewhere/build"))
        there = self.sum(*self.checkout("runner/_work/repository", "build-translator", llvm="/usr/local/Cellar/llvm/23.1.8"))
        self.assertEqual(here, there)

    def test_relative_paths_and_a_linked_capstone_count_the_same(self):
        root, build, listed = self.checkout("first", "build-translator")
        plain = self.sum(root, build, listed)
        self.assertEqual(self.sum(root, build, [os.path.relpath(name, build) if name.startswith(str(root)) else name for name in listed]), plain)
        linked, other, names = self.checkout("second", "build-translator")
        (linked / "3rdparty/capstone").rename(self.folder / "shared-capstone")
        (linked / "3rdparty/capstone").symlink_to(self.folder / "shared-capstone")
        self.assertEqual(self.sum(linked, other, names), plain)
        self.assertEqual(self.sum(linked, other, [name.replace(str(linked / "3rdparty/capstone"), str(self.folder / "shared-capstone")) for name in names]), plain)

    def test_every_input_counts(self):
        root, build, listed = self.checkout("first", "build-translator")
        sums = {self.sum(root, build, listed), *(self.sum(root, build, listed, tools={**TOOLS, name: "another"}) for name in TOOLS), self.sum(root, build, listed, settings={"environment": {"A": "1"}, "jobs": {}})}
        for file in ("tools/translator/src/Main.cpp", "tools/translator/runtime/GuestState.hpp", "3rdparty/capstone/cs.c", *tool.CMAKE_FILES):
            before = (root / file).read_text()
            (root / file).write_text(before + " ")
            sums.add(self.sum(root, build, listed))
            (root / file).write_text(before)
        self.assertEqual(len(sums), 10)

    def test_folders_ninja_lists_do_not_count(self):
        root, build, listed = self.checkout("first", "build-translator")
        self.assertEqual(self.sum(root, build, [*listed, ".", "..", "../3rdparty/capstone"]), self.sum(root, build, listed))

    def test_a_generated_source_is_refused(self):
        root, build, listed = self.checkout("first", "build-translator")
        generated = self.write(build / "generated.hpp")
        with self.assertRaises(tool.Failure):
            tool.repository_files(root, build, [*listed, str(generated)])

    def test_the_packagers_split_and_environment_count(self):
        plain = tool.packager_settings()
        self.assertEqual(tool.packager_settings(), plain)
        self.assertNotIn("/var/", json.dumps(plain))
        for name, value in (("MODULE_SHARD_CODE", 3 << 20), ("EBOOT_SHARDS", 12), ("TRANSLATOR_ENVIRONMENT", {})):
            with mock.patch.object(tool.packager, name, value):
                self.assertNotEqual(tool.packager_settings(), plain, name)


class NinjaBuild(Folder):
    def build(self, answers, tools=f"{TOOLS['llvm']}\n{TOOLS['compiler']}\n", compiler=TOOLS["compiler"]):
        root = self.folder / "checkout"
        folder = root / "build-translator"
        self.write(folder / "CMakeCache.txt", f"CMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_MAKE_PROGRAM:FILEPATH=/bin/ninja\nCMAKE_HOME_DIRECTORY:INTERNAL={root}/tools/translator\n")
        self.write(folder / "built-with.txt", tools)
        self.sdk = self.folder / "MacOSX.sdk"
        self.write(self.sdk / "SDKSettings.json", '{"Version": "27.3"}')
        self.write(self.sdk / "System/Library/CoreServices/SystemVersion.plist", plistlib.dumps({"ProductBuildVersion": "26C57"}).decode())
        self.write(root / "tools/translator/src/Main.cpp")
        build = tool.Build(folder)
        build.compiler = lambda: compiler
        build.ninja = lambda *arguments: answers[" ".join(arguments[:2])]
        return build

    def answers(self, **changes):
        return {"-n aps5-translator": "ninja: no work to do.\n", "-t inputs": "a.o\nlibx.a\n../tools/translator/src/Main.cpp\n",
                "-t deps": "a.o: #deps 2, deps mtime 1 (VALID)\n    ../tools/translator/src/Main.cpp\n    /opt/homebrew/include/llvm.h\n\n", **changes}

    def test_names_the_sources_the_program_was_built_from(self):
        build = self.build(self.answers())
        self.assertEqual(build.files(build.listed()), {"tools/translator/src/Main.cpp", *tool.CMAKE_FILES})

    def test_a_build_that_cannot_say_is_refused(self):
        for changes in ({"-n aps5-translator": "[1/1] Linking\n"}, {"-t inputs": "libx.a\n"}, {"-t deps": "a.o: #deps 2, deps mtime 1 (STALE)\n"}, {"-t deps": ""}):
            with self.subTest(changes), self.assertRaises(tool.Failure):
                self.build(self.answers(**changes)).listed()

    def test_names_llvm_the_compiler_and_the_sdk(self):
        build = self.build(self.answers())
        self.assertEqual(build.tools([f"{self.sdk}/usr/include/c++/v1/vector", "/opt/homebrew/include/llvm.h"]), TOOLS)

    def test_unknown_tools_are_refused(self):
        for tools in ("", "unknown\nunknown\n", "23.1.8\n"):
            with self.subTest(tools), self.assertRaises(tool.Failure):
                build = self.build(self.answers(), tools)
                build.tools([f"{self.sdk}/a.h"])
        build = self.build(self.answers())
        for listed in ([], ["/usr/include/a.h"], [f"{self.sdk}/a.h", "/other/MacOSX.sdk/a.h"], ["/other/MacOSX.sdk/a.h"]):
            with self.subTest(listed), self.assertRaises(tool.Failure):
                build.tools(listed)

    def test_a_compiler_changed_since_the_build_was_configured_is_refused(self):
        build = self.build(self.answers(), compiler="Apple clang version 22.0.0")
        with self.assertRaises(tool.Failure):
            build.tools([f"{self.sdk}/a.h"])

    def test_another_folder_is_no_build(self):
        with self.assertRaises(tool.Failure):
            tool.Build(self.folder)


class Records(Folder):
    def read(self, text):
        self.write(self.folder / tool.RECORD, text)
        return tool.Record.read(self.folder)

    def test_what_cannot_be_read_is_no_record(self):
        self.assertIsNone(tool.Record.read(self.folder))
        sound = {"version": 1, "inputs": A, "tools": TOOLS, "formerly": []}
        self.assertIsNotNone(self.read(json.dumps(sound)))
        for text in ("", "{", "[]", "null", "{}", *(json.dumps({**sound, **wrong}) for wrong in (
                {"version": 0}, {"version": "1"}, {"version": True}, {"inputs": ""}, {"inputs": None}, {"inputs": A + "\n"}, {"formerly": None}, {"formerly": [1]}, {"formerly": ["x"]}, {"tools": None}))):
            with self.subTest(text):
                self.assertIsNone(self.read(text))

    def test_a_record_survives_writing(self):
        (self.folder / tool.RECORD).parent.mkdir(parents=True)
        tool.Record(3, A, [B], TOOLS).write(self.folder)
        self.assertEqual(vars(tool.Record.read(self.folder)), {"version": 3, "inputs": A, "formerly": [B], "tools": TOOLS})

    def test_the_repositorys_record_is_sound(self):
        self.assertIsNotNone(tool.Record.read(REPOSITORY))

    def test_only_the_recorded_inputs_share_a_version(self):
        self.assertEqual(tool.toolkit_text(tool.Record(2, A, [B], TOOLS), A), f"output 2\nformerly {B}\n")
        self.assertEqual(tool.toolkit_text(tool.Record(2, A, [B], TOOLS), B), f"output 2+{B}\n")
        self.assertEqual(tool.toolkit_text(None, B), f"output 0+{B}\n")

    def test_what_a_pull_request_did(self):
        base = tool.Record(2, A, [], TOOLS)
        self.assertEqual(tool.decision(base, tool.Record(2, A, [], TOOLS), A), "same")
        self.assertEqual(tool.decision(base, tool.Record(2, B, [], TOOLS), B), "compare")
        self.assertEqual(tool.decision(base, tool.Record(3, B, [], TOOLS), B), "raised")
        self.assertEqual(tool.decision(None, tool.Record(1, B, [], TOOLS), B), "new")
        for head, inputs in ((None, A), (tool.Record(2, A, [], TOOLS), B), (tool.Record(1, B, [], TOOLS), B), (tool.Record(3, B, [A], TOOLS), B)):
            with self.subTest(head), self.assertRaises(tool.Failure):
                tool.decision(base, head, inputs)


class Comparison(Folder):
    def translator(self, name, body):
        path = self.write(self.folder / name, "#!/bin/sh\n" + body)
        path.chmod(0o755)
        return path

    def compare(self, before, after, every=False):
        elf = self.write(self.folder / "eboot.elf", "guest")
        parts = [("part", elf, [], {"APS5_TRANSLATOR_SHARD": "0/2"})]
        parts += [("other", self.write(self.folder / "other.elf", "other"), [], {"APS5_TRANSLATOR_SHARD": "0/2"})]
        with mock.patch("builtins.print") as printed:
            same = tool.compare_parts((self.translator("old", before), self.translator("new", after)), ({}, {}), parts, 1, 60, every)
        self.summary = printed.call_args.args[0]
        return same

    def test_equal_objects_pass_and_others_fail(self):
        copy = 'cat "$1" > "$2"\n'
        self.assertTrue(self.compare(copy, copy))
        self.assertFalse(self.compare(copy, copy + 'echo more >> "$2"\n'))
        self.assertFalse(self.compare(copy, "exit 1\n"))

    def test_two_failures_prove_nothing(self):
        self.assertFalse(self.compare("exit 1\n", "exit 1\n"))

    def test_a_part_neither_side_translates_is_counted_and_fails_a_game(self):
        half = 'case "$1" in *other.elf) exit 1;; esac\ncat "$1" > "$2"\n'
        self.assertTrue(self.compare(half, half))
        self.assertEqual(self.summary, "Translator output: 2 parts, 1 identical objects, 0 different, 1 that neither translated")
        self.assertFalse(self.compare(half, half, every=True))
        self.assertTrue(self.compare('cat "$1" > "$2"\n', 'cat "$1" > "$2"\n', every=True))

    def test_a_toolkits_translator_must_be_the_recorded_one(self):
        record = tool.Record(2, A, [], TOOLS)
        (self.folder / tool.RECORD).parent.mkdir(parents=True)
        record.write(self.folder)
        self.write(self.folder / "toolkit/output.txt", tool.toolkit_text(record, A))
        self.assertEqual(tool.base_translator(self.folder / "toolkit", self.folder), self.folder / "toolkit/aps5-translator")
        self.write(self.folder / "toolkit/output.txt", tool.toolkit_text(record, B))
        with self.assertRaises(tool.Failure):
            tool.base_translator(self.folder / "toolkit", self.folder)

    def test_only_the_parts_environment_reaches_the_translator(self):
        with mock.patch.dict(os.environ, {"APS5_TRANSLATOR_NO_INLINE": "1"}):
            self.assertTrue(self.compare('env | grep ^APS5_ > "$2"\n', 'echo APS5_TRANSLATOR_SHARD=0/2 > "$2"\n'))

    def test_guest_programs_are_found_and_shared_among_parts(self):
        def elf(kind, machine):
            return b"\x7fELF\x02" + bytes(11) + struct.pack("<HH", kind, machine)
        for name, data in (("eboot.elf", elf(2, 62)), ("Game.elf", elf(3, 62)), ("object.elf", elf(1, 62)), ("arm.elf", elf(2, 183)), ("text.elf", b"text")):
            (self.folder / name).write_bytes(data)
        parts = tool.fixture_parts([self.folder])
        self.assertEqual([(elf.name, options, environment) for _, elf, options, environment in parts if elf.name == "eboot.elf"],
                         [("eboot.elf", [], {}), ("eboot.elf", ["--discover"], {}), ("eboot.elf", [], {"APS5_TRANSLATOR_SHARD": "0/2"}), ("eboot.elf", [], {"APS5_TRANSLATOR_SHARD": "1/2"})])
        self.assertEqual({elf.name for _, elf, _, _ in parts}, {"eboot.elf", "Game.elf"})
        self.assertTrue(all(environment["APS5_TRANSLATOR_MODULE"] == "Game" for _, elf, _, environment in parts if elf.name == "Game.elf"))

    def test_the_part_with_the_largest_function_is_chosen(self):
        sizes = [[5]] * 24
        sizes[19] = [1, 900]
        self.assertEqual(tool.chosen_shards(sizes), [0, 8, 16, 19])
        self.assertEqual(tool.chosen_shards([[5]]), [0])


if __name__ == "__main__":
    unittest.main()
