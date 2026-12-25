import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import guest_imports
from import_audit import AuditError

GLOBAL, WEAK = 0x12, 0x22
BASE = 0x1000


def encoded(identifier):
    alphabet = guest_imports.MODULE_ID_ALPHABET
    return (alphabet[identifier // 64] if identifier > 63 else "") + alphabet[identifier % 64]


def title_elf(kind=0xfe18, name="module", needed=(), modules=(), symbols=(), rela=(), jump=(), soname="", sce=False, count="size", overlap=False, extra=()):
    strings = bytearray(b"\0")

    def string(text):
        strings.extend(text.encode() + b"\0")
        return len(strings) - len(text.encode()) - 1

    tags = [(1, string(library)) for library in needed]
    tags += [(0x61000045, identifier << 48 | string(module)) for identifier, module in modules]
    if name:
        tags.append((0x61000043, string(name)))
    if soname:
        tags.append((14, string(soname)))
    table = bytes(24) + b"".join(struct.pack("<IBBHQQ", string(symbol), info, 0, section, 0, 0) for symbol, info, section in symbols)
    relocations = b"".join(struct.pack("<QQq", 0x9000 + index * 8, symbol << 32 | relocation, 0) for index, (relocation, symbol) in enumerate((*rela, *jump)))
    chain = struct.pack(f"<4IQ I {len(symbols)}I", 1, 1, 1, 0, 0, 1 if symbols else 0, *([0] * (len(symbols) - 1) + [1] if symbols else []))
    blob = bytearray()

    def place(data):
        blob.extend(bytes(-len(blob) % 8))
        blob.extend(data)
        return len(blob) - len(data)

    places = {5: place(bytes(strings)), 6: place(table), 7: place(relocations), 0x6ffffef5: place(chain)}
    places[23] = places[7] + len(rela) * 24
    address = 0 if sce else BASE
    special = {5: 0x61000035, 6: 0x61000039, 7: 0x6100002f, 8: 0x61000031, 9: 0x61000033, 10: 0x61000037, 11: 0x6100003b, 2: 0x6100002d, 20: 0x6100002b, 23: 0x61000029}
    plain = {5: places[5] + address, 6: places[6] + address, 10: len(strings), 11: 24}
    if rela or overlap:
        plain |= {7: places[7] + address, 8: len(relocations) if overlap else len(rela) * 24, 9: 24}
    if jump:
        plain |= {23: places[23] + address, 2: len(jump) * 24, 20: 7}
    tags += [(special[tag] if sce else tag, value) for tag, value in plain.items()]
    if count == "size":
        tags.append((0x6100003f, len(table)))
    elif count == "gnu":
        tags.append((0x6ffffef5, places[0x6ffffef5] + BASE))
    tags += [*extra, (0, 0)]
    dynamic = place(b"".join(struct.pack("<QQ", *tag) for tag in tags))
    start = 64 + 3 * 56
    headers = [(1, 4, start, BASE, 0, len(blob), len(blob), 1), (2, 4, start + dynamic, BASE + dynamic, 0, len(tags) * 16, len(tags) * 16, 8),
               (0x61000000 if sce else 0, 4, start, 0, 0, len(blob), 0, 1)]
    header = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\2\1\1", kind, 62, 1, 0, 64, 0, 0, 64, 56, 3, 0, 0, 0)
    return header + b"".join(struct.pack("<IIQQQQQQ", *segment) for segment in headers) + bytes(blob)


class GuestImportTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def file(self, relative, **parts):
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(title_elf(**parts))
        return path

    def read(self, **parts):
        return guest_imports.read_image(self.file("module.prx", **parts))

    def references(self, **parts):
        return [(symbol.name, symbol.library, symbol.weak) for symbol in self.read(**parts).references]

    def write(self, executable, *modules):
        output = self.root / "output"
        output.mkdir()
        written, copies = guest_imports.write_registries(executable, modules, output)
        lists = {path.name.removesuffix(".registry.json"): [(entry["nid"], entry["library"], entry["weak"]) for entry in json.loads(path.read_text())] for path in written}
        needed = {path.name.removesuffix(".needed.json"): json.loads(path.read_text()) for path in output.glob("*.needed.json")}
        self.assertEqual(set(lists), set(needed))
        return lists, needed, copies

    BASIC = {"needed": ("libkernel.prx", "libSceNet.prx"), "modules": ((1, "libkernel"), (70, "libSceNet")),
             "symbols": (("aaaaaaaaaaa#A#B", GLOBAL, 0), ("bbbbbbbbbbb#A#" + encoded(70), WEAK, 0), ("ccccccccccc#A#B", GLOBAL, 0), ("ddddddddddd#A#A", GLOBAL, 5)),
             "rela": ((8, 0), (6, 2), (1, 4)), "jump": ((7, 1), (7, 2))}
    EXPECTED = [("bbbbbbbbbbb", "libSceNet.prx", True), ("aaaaaaaaaaa", "libkernel.prx", False), ("bbbbbbbbbbb", "libSceNet.prx", True)]

    def test_every_relocation_against_an_import_is_a_reference_with_its_library(self):
        self.assertEqual(self.references(**self.BASIC), self.EXPECTED)

    def test_the_tables_are_found_in_every_layout(self):
        for layout in ({"sce": True}, {"count": "gnu"}, {"overlap": True}):
            with self.subTest(layout=layout):
                self.assertEqual(self.references(**self.BASIC, **layout), self.EXPECTED)

    def test_a_library_is_named_as_the_file_the_title_needs(self):
        for module, needed, expected in (("libSceFont", "libSceFont-module.prx", "libSceFont-module.prx"), ("libSceSsl", "libSceSsl2.prx", "libSceSsl2.prx"),
                                         ("libSceGnmDriver", "libSceGnmDriver_padebug.prx", "libSceGnmDriver_padebug.prx"),
                                         ("libcohtml.Prospero", "libcohtml_Prospero.sprx", "libcohtml_Prospero.sprx"), ("libSceNet", "libSceNetCtl.prx", "")):
            with self.subTest(module=module):
                self.assertEqual(self.references(needed=(needed,), modules=((1, module),), symbols=(("aaaaaaaaaaa#A#B", GLOBAL, 0),), jump=((7, 1),)), [("aaaaaaaaaaa", expected, False)])

    def test_a_symbol_without_a_module_or_of_the_own_module_has_no_library(self):
        self.assertEqual(self.references(modules=((1, "libkernel"),), needed=("libkernel.prx",), symbols=(("plain_name", GLOBAL, 0), ("aaaaaaaaaaa#A#A", GLOBAL, 0)), jump=((7, 1), (7, 2))),
                         [("plain_name", "", False), ("aaaaaaaaaaa", "", False)])

    def test_unreadable_tables_are_an_error_that_names_the_problem(self):
        import_a = {"symbols": (("aaaaaaaaaaa#A#C", GLOBAL, 0),), "jump": ((7, 1),)}
        for parts, message in (({**import_a, "modules": ((1, "libkernel"),)}, "unknown import module ID"),
                               ({"symbols": (("aaaaaaaaaaa#A#!", GLOBAL, 0),), "modules": ((1, "libkernel"),)}, "invalid import module ID"),
                               ({"symbols": (("aaaaaaaaaaa#A", GLOBAL, 0),), "modules": ((1, "libkernel"),)}, "invalid qualified import"),
                               ({"modules": ((1, "libkernel"), (1, "libc"))}, "duplicate import module ID"),
                               ({"modules": ((1, "libkernel"),), "extra": ((0x6100000f, 2 << 48),)}, "mixes PS4 and PS5"),
                               ({**import_a, "modules": ((2, "a.b"),), "needed": ("a.b.sprx", "a_b.prx")}, "matches several needed libraries"),
                               ({"needed": ("../libc.prx",)}, "invalid needed library name"),
                               ({"count": "none"}, "how many symbols"), ({"extra": ((17, 0),)}, "DT_REL"), ({"extra": ((10, 1),)}, "conflicting duplicate"),
                               ({"extra": ((0x61000035, 0),)}, "missing or ambiguous"), ({"rela": ((99, 0),)}, "unsupported relocation type 99"),
                               ({"rela": ((6, 9),)}, "symbol 9"), ({"symbols": (("aaaaaaaaaaa", GLOBAL, 0),), "rela": ((18, 1),)}, "does not fit")):
            with self.subTest(message=message), self.assertRaisesRegex(AuditError, message):
                self.read(**parts)

    def test_a_cut_file_is_an_error_at_every_length(self):
        data = title_elf(**self.BASIC)
        path = self.root / "cut.prx"
        for length in range(0, len(data), 7):
            path.write_bytes(data[:length])
            with self.assertRaises(AuditError):
                guest_imports.read_image(path)

    def test_imports_from_the_titles_own_modules_are_left_out(self):
        executable = self.file("eboot.elf", kind=0xfe10, needed=("libGame.prx", "libkernel.prx"), modules=((1, "libGame"), (2, "libkernel")),
                               symbols=(("aaaaaaaaaaa#A#B", GLOBAL, 0), ("bbbbbbbbbbb#A#B", GLOBAL, 0), ("aaaaaaaaaaa#A#C", GLOBAL, 0), ("ddddddddddd", GLOBAL, 0)), jump=((7, 1), (7, 2), (7, 3), (7, 4)))
        module = self.file("sce_module/libGame.prx", needed=("libkernel.sprx", "libGame.prx"), modules=((1, "libkernel"),),
                           symbols=(("aaaaaaaaaaa#A#A", GLOBAL, 3), ("ddddddddddd#A#A", GLOBAL, 3), ("eeeeeeeeeee#A#B", GLOBAL, 0)), jump=((7, 3),))
        lists, needed, copies = self.write(executable, module)
        self.assertEqual(lists, {"app": [("bbbbbbbbbbb", "libGame.prx", False), ("aaaaaaaaaaa", "libkernel.prx", False)],
                                 "app.libGame.prx.guest.prx": [("eeeeeeeeeee", "libkernel.sprx", False)]})
        self.assertEqual(needed, {"app": ["libkernel.prx"], "app.libGame.prx.guest.prx": ["libkernel.prx"]})
        self.assertEqual(copies, {})

    def test_a_title_module_is_known_by_its_file_its_file_name_tag_and_its_module_name(self):
        for needed, parts in (("one.prx", {}), ("one.sprx", {}), ("two.prx", {"soname": "two.prx"}), ("three.prx", {"name": "three"})):
            with self.subTest(needed=needed):
                images = {self.root / "one.prx": guest_imports.read_image(self.file("one.prx", **parts))}
                title = guest_imports.TitleModules(guest_imports.read_image(self.file("eboot.elf", needed=(needed,))), images)
                self.assertEqual(title.names[needed], self.root / "one.prx")

    def test_a_name_that_fits_several_modules_is_an_error(self):
        first, second = self.file("a/one.prx", name="same"), self.file("a/two.prx", name="same", needed=("same.prx",))
        with self.assertRaisesRegex(AuditError, "matches several files"):
            self.write(self.file("eboot.elf"), first, second)
        with self.assertRaisesRegex(AuditError, "also used by"):
            guest_imports.write_registries(self.file("eboot.elf"), [first, self.file("b/one.prx")], self.root / "output")

    def test_a_backup_copy_beside_its_module_is_left_out(self):
        module, copy = self.file("a/one.prx", name="one"), self.file("a/one.prx.bak", name="one")
        other = self.file("a/one.prx.dat", name="other")
        lists, _, copies = self.write(self.file("eboot.elf"), module, copy, other)
        self.assertEqual(copies, {copy: module})
        self.assertEqual(set(lists), {"app", "app.one.prx.guest.prx", "app.one.prx.dat.guest.prx"})

    def test_an_executable_is_not_accepted_as_a_module(self):
        with self.assertRaisesRegex(AuditError, "not a shared module"):
            self.write(self.file("eboot.elf"), self.file("odd.prx", kind=0xfe10))


if __name__ == "__main__":
    unittest.main()
