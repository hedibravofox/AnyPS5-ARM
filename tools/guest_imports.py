import json
import re
import struct
from dataclasses import dataclass, field

from import_audit import AuditError, cstring, take, unpack

MODULE_SUFFIXES = (".prx", ".sprx", ".suprx", ".debug_prx")
MODULE_ID_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-"
LIBRARY_ALIASES = {"libmonosgen": "libmonosgen-2_0", "libSceGnmDriver": "libSceGnmDriver_padebug", "libSceSsl": "libSceSsl2"}
FILE_ALIASES = {"libSceGnmDriver_padebug.prx": "libSceGnmDriver.prx", "libSceSsl2.prx": "libSceSsl.prx"}
BAD_NAME = re.compile(r"[/\\:$\r\n]")
SCE_DYNLIBDATA = 0x61000000
SCE_SYMTABSZ = 0x6100003f
GNU_HASH = 0x6ffffef5
SHARED_MODULE_TYPES = (3, 0xfe18)
NEEDED_MODULE_TAGS = (0x61000045, 0x6100000f)
OWN_MODULE_TAGS = (0x61000043, 0x6100000d)
REPEATED_TAGS = {1, *NEEDED_MODULE_TAGS, *OWN_MODULE_TAGS}
TABLE_TAGS = {2, 4, 5, 6, 7, 8, 9, 10, 11, 14, 17, 18, 19, 20, 23, SCE_SYMTABSZ, GNU_HASH, *range(0x61000029, 0x6100003c, 2)}
SYMBOL_RELOCATIONS = {1, 6, 7, 16, 17, 18}
TLS_RELOCATIONS = {16, 17, 18}
TLS_SYMBOL = 6


@dataclass
class Symbol:
    name: str
    library: str
    qualified: bool
    defined: bool
    weak: bool
    exported: bool


@dataclass
class Image:
    kind: int
    soname: str = ""
    module_names: list = field(default_factory=list)
    needed: list = field(default_factory=list)
    symbols: list = field(default_factory=list)
    references: list = field(default_factory=list)


def module_suffix(name):
    return next((suffix for suffix in MODULE_SUFFIXES if name.endswith(suffix)), "")


def module_stem(name):
    return name.removesuffix(module_suffix(name))


def library_file(name):
    file = module_stem(name) + ".prx" if module_suffix(name) else name
    return FILE_ALIASES.get(file, file)


def comparable(name):
    return module_stem(name).removesuffix("-module").replace(".", "_")


def declared_module(symbol, modules, own, path):
    parts = symbol.split("#", 2)
    if not modules or len(parts) == 1:
        return ""
    if len(parts) == 2 or not parts[2]:
        raise AuditError(f"{path}: invalid qualified import {symbol!r}")
    identifier = 0
    for character in parts[2]:
        digit = MODULE_ID_ALPHABET.find(character)
        identifier = identifier * 64 + digit
        if digit < 0 or identifier > 0xffff:
            raise AuditError(f"{path}: invalid import module ID in {symbol!r}")
    if identifier not in modules:
        if identifier in own:
            return ""
        raise AuditError(f"{path}: unknown import module ID in {symbol!r}")
    if not modules[identifier] or BAD_NAME.search(modules[identifier]):
        raise AuditError(f"{path}: invalid import module name {modules[identifier]!r}")
    return modules[identifier]


def needed_library(name, needed, path):
    if not name:
        return ""
    if not module_suffix(name):
        name += ".prx"
    if name in needed:
        return name
    wanted = comparable(name)
    for candidate in dict.fromkeys((wanted, LIBRARY_ALIASES.get(wanted, wanted))):
        matches = {library for library in needed if comparable(library) == candidate}
        if len(matches) > 1:
            raise AuditError(f"{path}: import module {name} matches several needed libraries: {', '.join(sorted(matches))}")
        if matches:
            return matches.pop()
    return ""


class Tables:
    def __init__(self, path, data):
        self.path, self.data = path, data
        header = unpack("<16sHHIQQQIHHHHHH", data, 0, path, "ELF header")
        if header[0][:7] != b"\x7fELF\2\1\1" or header[2] != 62 or header[9] != 56 or not header[10]:
            raise AuditError(f"{path}: expected a little-endian x86-64 ELF64 file with program headers")
        self.kind = header[1]
        self.segments = [unpack("<IIQQQQQQ", data, header[5] + index * 56, path, f"program header {index}") for index in range(header[10])]
        dynamic = self.only(2, "dynamic segment")
        self.tags, self.repeated = {}, []
        for position in range(dynamic[2], dynamic[2] + dynamic[5] - 15, 16):
            tag, value = unpack("<QQ", data, position, path, "dynamic entry")
            if tag == 0:
                break
            if tag in REPEATED_TAGS:
                self.repeated.append((tag, value))
            elif tag in TABLE_TAGS and self.tags.setdefault(tag, value) != value:
                raise AuditError(f"{path}: conflicting duplicate dynamic tag 0x{tag:x}")
        else:
            raise AuditError(f"{path}: dynamic segment is not terminated by DT_NULL")
        if self.tags.keys() & {17, 18, 19}:
            raise AuditError(f"{path}: DT_REL relocations are not supported")

    def only(self, kind, what):
        found = [segment for segment in self.segments if segment[0] == kind]
        if len(found) != 1:
            raise AuditError(f"{self.path}: expected one {what}, found {len(found)}")
        return found[0]

    def names_a_module(self):
        return any(tag in OWN_MODULE_TAGS for tag, _ in self.repeated)

    def values(self, tag):
        return [value for found, value in self.repeated if found == tag]

    def has(self, *tags):
        return any(tag in self.tags for tag in tags)

    def value(self, standard, sce, what):
        if (standard in self.tags) == (sce in self.tags):
            raise AuditError(f"{self.path}: missing or ambiguous dynamic tag for the {what}")
        return self.tags[standard] if standard in self.tags else self.tags[sce]

    def mapped(self, address, size, what):
        for kind, _, offset, virtual, _, file_size, _, _ in self.segments:
            if kind == 1 and virtual <= address and address - virtual + size <= file_size:
                return offset + address - virtual
        raise AuditError(f"{self.path}: {what} at address 0x{address:x} is outside the file-backed load segments")

    def table(self, standard, sce, size, what):
        value = self.value(standard, sce, what)
        if standard in self.tags:
            offset = self.mapped(value, size, what)
        else:
            block = self.only(SCE_DYNLIBDATA, "SCE dynamic library data segment")
            if value + size > block[5]:
                raise AuditError(f"{self.path}: {what} exceeds the SCE dynamic library data segment")
            offset = block[2] + value
        take(self.data, offset, size, self.path, what)
        return offset

    def relocations(self, address, size, what):
        if not self.has(*address, *size):
            return 0, 0
        length = self.value(*size, f"{what} size")
        if length % 24:
            raise AuditError(f"{self.path}: {what} size {length} is not a multiple of 24")
        return self.table(*address, length, what), length

    def gnu_hash_symbols(self):
        def words(address, count):
            return unpack(f"<{count}I", self.data, self.mapped(address, count * 4, "GNU hash table"), self.path, "GNU hash table")

        table = self.tags[GNU_HASH]
        buckets, first, bloom, _ = words(table, 4)
        chains = table + 16 + bloom * 8 + buckets * 4
        last = max(words(chains - buckets * 4, buckets), default=0)
        if last and last < first:
            raise AuditError(f"{self.path}: invalid GNU hash bucket {last}")
        while last and not words(chains + (last - first) * 4, 1)[0] & 1:
            last += 1
        referenced = 0
        for address, size in (((7, 0x6100002f), (8, 0x61000031)), ((23, 0x61000029), (2, 0x6100002d))):
            offset, length = self.relocations(address, size, "relocation table")
            for info in struct.unpack_from("<" + "8xQ8x" * (length // 24), self.data, offset):
                referenced = max(referenced, info >> 32)
        return max(first, last + 1, referenced + 1)

    def symbol_bytes(self):
        if SCE_SYMTABSZ in self.tags:
            size = self.tags[SCE_SYMTABSZ]
        elif 4 in self.tags:
            size = unpack("<II", self.data, self.mapped(self.tags[4], 8, "SysV hash table"), self.path, "SysV hash header")[1] * 24
        elif GNU_HASH in self.tags:
            size = self.gnu_hash_symbols() * 24
        else:
            raise AuditError(f"{self.path}: the dynamic segment does not say how many symbols there are")
        if not size or size % 24:
            raise AuditError(f"{self.path}: invalid dynamic symbol table size {size}")
        return size


def read_image(path):
    data = path.read_bytes()
    tables = Tables(path, data)
    string_size = tables.value(10, 0x61000037, "string table size")
    strings = tables.table(5, 0x61000035, string_size, "dynamic string table")

    def string(offset, what):
        return cstring(data, strings + offset, strings + string_size, path, what)

    image = Image(tables.kind)
    image.needed = list(dict.fromkeys(string(value, "needed library name") for value in tables.values(1)))
    for name in image.needed:
        if not name or BAD_NAME.search(name):
            raise AuditError(f"{path}: invalid needed library name {name!r}")
    if 14 in tables.tags:
        image.soname = string(tables.tags[14], "module file name")
    own = [value for tag in OWN_MODULE_TAGS for value in tables.values(tag)]
    image.module_names = [string(value & 0xffffffff, "module name") for value in own]
    own = {value >> 48 for value in own}
    imported = [tables.values(tag) for tag in NEEDED_MODULE_TAGS]
    if all(imported):
        raise AuditError(f"{path}: mixes PS4 and PS5 needed-module tags")
    modules = {}
    for value in imported[0] or imported[1]:
        if value >> 48 in modules:
            raise AuditError(f"{path}: duplicate import module ID {value >> 48}")
        modules[value >> 48] = string(value & 0xffffffff, "import module name")
    symbol_size = tables.symbol_bytes()
    if tables.value(11, 0x6100003b, "symbol entry size") != 24:
        raise AuditError(f"{path}: unsupported symbol entry size")
    kinds = []
    libraries = {}
    for name, info, other, section, _, _ in struct.iter_unpack("<IBBHQQ", take(data, tables.table(6, 0x61000039, symbol_size, "dynamic symbol table"), symbol_size, path, "dynamic symbol table")):
        qualified = string(name, "dynamic symbol name") if name else ""
        library = ""
        if not section:
            declared = declared_module(qualified, modules, own, path)
            if declared not in libraries:
                libraries[declared] = needed_library(declared, image.needed, path)
            library = libraries[declared]
        exported = section != 0 and info >> 4 != 0 and other & 3 in (0, 3)
        image.symbols.append(Symbol(qualified.split("#", 1)[0], library, "#" in qualified, section != 0, info >> 4 == 2, exported))
        kinds.append(info & 15)
    rela, rela_size = tables.relocations((7, 0x6100002f), (8, 0x61000031), "relocation table")
    jump, jump_size = tables.relocations((23, 0x61000029), (2, 0x6100002d), "jump relocation table")
    if (rela_size and tables.value(9, 0x61000033, "relocation entry size") != 24) or (jump_size and tables.value(20, 0x6100002b, "jump relocation type") != 7):
        raise AuditError(f"{path}: only 24-byte RELA relocations are supported")
    positions = [position for position in range(rela, rela + rela_size, 24) if not jump <= position < jump + jump_size]
    for position in (*positions, *range(jump, jump + jump_size, 24)):
        kind, index = struct.unpack_from("<II", data, position + 8)
        if kind in (0, 8):
            continue
        if kind not in SYMBOL_RELOCATIONS or index >= len(image.symbols):
            raise AuditError(f"{path}: unsupported relocation type {kind} or symbol {index} at 0x{position:x}")
        if (kind in TLS_RELOCATIONS) != (kinds[index] == TLS_SYMBOL) and index and image.symbols[index].name:
            raise AuditError(f"{path}: relocation type {kind} does not fit symbol {image.symbols[index].name}")
        if image.symbols[index].name and not image.symbols[index].defined:
            image.references.append(image.symbols[index])
    return image


def without_backup_copies(images):
    def same(copy, original):
        if copy.soname or original.soname:
            return copy.soname == original.soname
        return bool(copy.module_names) and copy.module_names == original.module_names

    kept, copies = {}, {}
    for path, image in images.items():
        original = next((other for other in images if other.parent == path.parent and other.name != path.name
                         and path.name.startswith(other.name) and same(image, images[other])), None)
        if original is None:
            kept[path] = image
        else:
            copies[path] = original
    return kept, copies


class TitleModules:
    def __init__(self, main, images):
        self.images = images
        self.names = {}
        for path, image in images.items():
            for name in {path.name, image.soname} - {""}:
                if self.names.setdefault(name, path) != path:
                    raise AuditError(f"{path}: module name {name} is also used by {self.names[name]}")
        for name in main.needed:
            self.identify(name, lambda path, image: module_suffix(name) and module_stem(path.name) == module_stem(name))
        for name in dict.fromkeys([*main.needed, *(name for image in images.values() for name in image.needed)]):
            self.identify(name, lambda path, image: {name, module_stem(name)} & set(image.module_names))
        self.exports = {path: {symbol.name for symbol in image.symbols if symbol.exported} for path, image in images.items()}
        self.every_export = set().union(*self.exports.values())

    def identify(self, name, matches):
        if name in self.names:
            return
        found = [path for path, image in self.images.items() if matches(path, image)]
        if len(found) > 1:
            raise AuditError(f"needed module {name} matches several files: {', '.join(map(str, found))}")
        if found:
            self.names[name] = found[0]

    def provides(self, symbol):
        if symbol.library:
            return symbol.library in self.names and symbol.name in self.exports[self.names[symbol.library]]
        return symbol.name in self.every_export

    def outside_imports(self, image):
        return [symbol for symbol in image.references if not self.provides(symbol)]

    def outside_libraries(self, image):
        return list(dict.fromkeys(library_file(name) for name in image.needed if name not in self.names))


def read_module(path):
    image = read_image(path)
    if image.kind not in SHARED_MODULE_TYPES:
        raise AuditError(f"{path}: not a shared module (ELF type 0x{image.kind:x})")
    return image


def write_registries(executable, modules, output):
    main = read_image(executable)
    images, copies = without_backup_copies({path: read_module(path) for path in modules})
    title = TitleModules(main, images)
    written = []
    for stem, image in (("app", main), *((f"app.{path.name}.guest.prx", image) for path, image in images.items())):
        registry = output / f"{stem}.registry.json"
        if registry.exists():
            raise AuditError(f"{registry}: two modules have the same file name")
        entries = [{"nid": symbol.name, "library": symbol.library, "weak": symbol.weak} for symbol in title.outside_imports(image)]
        registry.write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8")
        (output / f"{stem}.needed.json").write_text(json.dumps(title.outside_libraries(image), indent=2) + "\n", encoding="utf-8")
        written.append(registry)
    return written, copies
