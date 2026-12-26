"""Turns a title's dump into a native arm64 macOS application, without Rosetta and without a per-title setting.

    python3 tools/package_native_title.py prepare --dump <dump> --work <dir>
    python3 tools/package_native_title.py translate --work <dir> --translator <dir> [--jobs 4] [--shards 24]
    python3 tools/package_native_title.py link --work <dir> --libs <arm64 prx dir> --translator <dir> [--build <dir> | --host-abi <file>] [--jobs 4]
    python3 tools/package_native_title.py bundle --work <dir> --libs <arm64 prx dir> --dump <dump> [--copy-game] <Title.app>
    python3 tools/package_native_title.py check <Title.app>
    python3 tools/package_native_title.py stage-translator --translator <build dir> <output dir>
    python3 tools/package_native_title.py host-abi --libs <arm64 prx dir> [--build <dir>] [--jobs 4] <host_abi.c>

prepare finds the title's own code: eboot.bin and every .prx or .sprx module anywhere in the dump,
whatever their number and wherever they lie; of a module that lies in several folders it takes one copy
and names the others. Two folders are never read: `fakelib`, the console's own
system libraries a dump carries to start on an older firmware, which the engine's libraries replace, and
`sce_sys`, the title's metadata. Each module is unwrapped to an ELF in <work>/inputs, the title's patches
in tools/macos/patches are applied to the eboot's ELF, and <work>/title.json lists the modules. The dump
is only read.

translate runs aps5-translator: one discovery of the eboot, then the eboot in --shards shards, at most
--jobs at once, into <work>/objects. A module becomes one object, or, since a job's memory grows by about
1 GB with each MiB of code, one shard for each 2 MiB of code after a discovery of its own. A job that ended
keeps its object, so the step continues where an earlier run stopped. The discoveries start first, then
the jobs with the largest functions, which take the longest. A job waits while it and the running ones may
need more than --memory-gb together, counting one short peak for a large function; one job always runs.

link binds every object into one arm64 program, <work>/link/eboot. A module's exports win over the
engine libraries'; a name several modules export stays with the module whose library an importer names,
else with the first, and inside the others. Each imported NID binds to the library the guest names for it; an NID no library
exports is linked to a stub that names it and aborts, and <work>/link/stubbed.txt lists them.
tools/translator/host_abi.py reads the engine build the libraries come from (--build, by default the build
folder that holds --libs) and writes how to call the exports whose arm64 calling convention differs from
the console's; without these tables such a call passes its arguments wrongly. A missing object stops the
step; --incomplete links what is there for a check of the link alone, and the bundle made from it refuses
to start.

bundle makes the application: the program, the engine libraries, a launch script that names the macOS it needs on an older one (CMakeLists.txt's ANYPS5_MACOS_MINIMUM), and the game data as a link to the dump or, with --copy-game, a copy. Every file is signed ad hoc.

check reads a bundle: every program and library is arm64 with a valid signature, every library they name
is inside the bundle or part of macOS, and every name one file imports from another is exported there.

stage-translator copies a translator build with every library it loads from outside macOS (LLVM's z3 and
zstd from a package manager) beside it and points the copies at each other, so that a later update of the
package manager's libraries does not stop it. translate, link and bundle take the staged folder as
--translator. output.txt beside them says which output version tools/translator/output_version.py gives it."""
import argparse
import collections
import json
import math
import mmap
import os
import plistlib
import re
import shutil
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS / "macos"))
sys.path.insert(0, str(TOOLS / "translator"))
import game_patches
import link_native
import minimum_macos
import package_macos_app

SKIPPED_FOLDERS = {"fakelib", "sce_sys"}
MODULE_SUFFIXES = {".prx", ".sprx"}
STANDARD_MODULE_FOLDERS = ("sce_module", "sce_modules", "prx")
ELF_MAGIC = b"\x7fELF"
NID = re.compile(r"_[A-Za-z0-9+-]{11}")
NID_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-"
SYSTEM_PREFIXES = ("/usr/lib/", "/System/")
MODULE_SHARD_CODE = 2 << 20
DISCOVERY_MAGIC = 0x3353494435535041
MEMORY_PER_CODE_BYTE = 896
MEMORY_PER_DISCOVERED_BYTE = 16
MEMORY_PER_LARGEST_INSTRUCTION = 80 << 10
LARGEST_FUNCTION_MEMORY = 10 << 30
CODE_BYTES_PER_INSTRUCTION = 4
LARGE_FUNCTION = 2800
TRANSLATOR_ENVIRONMENT = {"APS5_TRANSLATOR_LLVM_ARGS": "-enable-machine-outliner=never", "APS5_TRANSLATOR_TIMING": "1"}
EBOOT_SHARDS = 24
GUEST_WINDOW = (0x7000000000, 0x8C00000000)
IMPORT_LIBRARY = 0x61000049
SYMBOL_TABLE_SIZE = 0x6100003F
SYMBOL_RELOCATIONS = (1, 6, 7)
THREAD_LOCAL = 6

LAUNCH = """#!/bin/sh
here="$(cd "$(dirname "$0")" && pwd)"
system="$(sw_vers -productVersion)"
if [ "${{system%%.*}}" -lt {minimum} ]; then
    echo "AnyPS5: {title_id} needs macOS {minimum} or later; this Mac has macOS $system." >&2
    exit 1
fi
export ANYPS5_SHADER_CACHE_DIR="${{ANYPS5_SHADER_CACHE_DIR:-$HOME/Library/Caches/{identifier}/shader_cache}}"
mkdir -p "$ANYPS5_SHADER_CACHE_DIR" "$HOME/Library/Logs/AnyPS5"
cd "$here/../Resources/game" || exit 1
exec "$here/eboot" "$@" >> "$HOME/Library/Logs/AnyPS5/{title_id}.log" 2>&1
"""

LAUNCH_INCOMPLETE = """#!/bin/sh
echo "AnyPS5: this title's translation is incomplete (missing: {missing}); translate the rest and link again." >&2
exit 1
"""

RESOLVER = """#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
void* aps5_link_resolve(const char* library, const char* name) {
    void* handle = dlopen(library, RTLD_LAZY | RTLD_LOCAL);
    void* symbol = handle ? dlsym(handle, name) : NULL;
    if (symbol == NULL) {
        fprintf(stderr, "[native] import %s not found in %s\\n", name, library);
        abort();
    }
    return symbol;
}
"""

THUNK = """\t.data
\t.p2align 3
slot{index}:
\t.quad 0
name{index}:
\t.asciz "{name}"
library{index}:
\t.asciz "@rpath/{library}.prx"
\t.text
\t.p2align 2
\t.globl "{symbol}"
"{symbol}":
\tadrp x16, slot{index}@PAGE
\tldr x16, [x16, slot{index}@PAGEOFF]
\tcbz x16, 1f
\tbr x16
1:
\tstp x29, x30, [sp, #-224]!
\tmov x29, sp
\tstp x0, x1, [sp, #16]
\tstp x2, x3, [sp, #32]
\tstp x4, x5, [sp, #48]
\tstp x6, x7, [sp, #64]
\tstr x8, [sp, #80]
\tstp q0, q1, [sp, #96]
\tstp q2, q3, [sp, #128]
\tstp q4, q5, [sp, #160]
\tstp q6, q7, [sp, #192]
\tadrp x0, library{index}@PAGE
\tadd x0, x0, library{index}@PAGEOFF
\tadrp x1, name{index}@PAGE
\tadd x1, x1, name{index}@PAGEOFF
\tbl _aps5_link_resolve
\tadrp x16, slot{index}@PAGE
\tstr x0, [x16, slot{index}@PAGEOFF]
\tmov x16, x0
\tldp x0, x1, [sp, #16]
\tldp x2, x3, [sp, #32]
\tldp x4, x5, [sp, #48]
\tldp x6, x7, [sp, #64]
\tldr x8, [sp, #80]
\tldp q0, q1, [sp, #96]
\tldp q2, q3, [sp, #128]
\tldp q4, q5, [sp, #160]
\tldp q6, q7, [sp, #192]
\tldp x29, x30, [sp], #224
\tbr x16
"""


class Failure(Exception):
    pass


def run(*command, **options):
    return subprocess.run([str(part) for part in command], check=True, **options)


def output(*command):
    return subprocess.run([str(part) for part in command], capture_output=True, text=True, check=True).stdout


def sign(path):
    run("codesign", "--force", "--sign", "-", path, capture_output=True)


def find_modules(dump):
    """The title's code files below `dump`, the eboot first: (path, is the eboot) pairs. Hidden files and
    folders are not the title's: a launcher keeps its own there, and macOS adds ._ files on some drives."""
    eboot = dump / "eboot.bin"
    if not eboot.is_file():
        raise Failure(f"no eboot.bin in {dump}")
    found = []
    for folder, folders, files in os.walk(dump):
        folders[:] = sorted(name for name in folders if not name.startswith(".") and name.casefold() not in SKIPPED_FOLDERS)
        found.extend(Path(folder) / name for name in sorted(files) if not name.startswith(".") and Path(name).suffix.casefold() in MODULE_SUFFIXES)
    return [(eboot, True), *((path, False) for path in found)]


def module_copies(paths):
    """The copies of a module to leave out, each with the copy used in its place: a module is known by its
    file name, as when the program loads it. The copy in a standard folder is used, else the one nearest to
    the eboot, the first by path among equals. The launcher has the same rule (Installer.duplicateModules);
    Fixtures/module-copies.json among its tests holds the cases both are tested with."""
    def rank(path):
        folder = path.parent.as_posix()
        standard = folder.lower() in STANDARD_MODULE_FOLDERS
        return (STANDARD_MODULE_FOLDERS.index(folder.lower()) if standard else len(STANDARD_MODULE_FOLDERS) + len(path.parent.parts), path.as_posix())
    used, copies = {}, {}
    for path in sorted(paths, key=rank):
        first = used.setdefault(path.name, path)
        if first is not path:
            copies[path] = first
    return copies


def module_names(paths):
    """A name for each module that can be part of a symbol: its file name without the ending, other
    characters replaced, made different from the names before it."""
    names = []
    for path in paths:
        base = re.sub(r"[^A-Za-z0-9]", "_", path.stem)
        if base[:1].isdigit() or not base:
            base = "m" + base
        name, number = base, 2
        while name in names or name == "eboot":
            name = f"{base}_{number}"
            number += 1
        names.append(name)
    return names


def program_headers(data):
    if data[:4] != ELF_MAGIC:
        raise Failure("not an ELF file")
    offset, = struct.unpack_from("<Q", data, 32)
    count, = struct.unpack_from("<H", data, 56)
    return [struct.unpack_from("<IIQQQQQQ", data, offset + 56 * index) for index in range(count)]


def elf_file_offset(headers, address, length=1):
    for kind, _, offset, vaddr, _, size, _, _ in headers:
        if kind == 1 and vaddr <= address and address + length <= vaddr + size:
            return offset + address - vaddr
    raise Failure(f"address {address:#x} is in no load segment")


def patch_elf(data, title):
    """Applies a title's patches (tools/macos/game_patches.py) to its eboot's ELF; returns (name, state) pairs."""
    headers = program_headers(data)
    base = int(title["imageBase"], 16) if "imageBase" in title else 0
    results = []
    for patch in title.get("patches", []):
        planned, state = [], None
        for edit in patch["edits"]:
            original, replacement = bytes.fromhex(edit["original"]), bytes.fromhex(edit["replacement"])
            if len(original) != len(replacement):
                raise Failure(f"{patch['name']}: original and replacement at {edit['address']} differ in length")
            place = elf_file_offset(headers, int(edit["address"], 16) - base, len(original))
            current = bytes(data[place:place + len(original)])
            if current == original:
                planned.append((place, replacement))
            elif current != replacement:
                state = f"skipped: {edit['address']} holds {current.hex()}, expected {original.hex()}"
                break
        if state is None:
            state = "applied" if planned else "already applied"
            for place, replacement in planned:
                data[place:place + len(replacement)] = replacement
        results.append((patch["name"], state))
    return results


def title_id_of(dump):
    return package_macos_app.title_metadata(dump)[0]


def prepare(arguments):
    dump, work = arguments.dump.resolve(), arguments.work.resolve()
    inputs = work / "inputs"
    inputs.mkdir(parents=True, exist_ok=True)
    found = find_modules(dump)
    copies = module_copies([path.relative_to(dump) for path, _ in found[1:]])
    modules = [(path, is_eboot) for path, is_eboot in found if path.relative_to(dump) not in copies]
    names = ["eboot", *module_names([path for path, _ in modules[1:]])]
    listed = []
    for (path, _), name in zip(modules, names):
        elf = inputs / f"{name}.elf"
        if path.read_bytes()[:4] == ELF_MAGIC:
            shutil.copyfile(path, elf)
        else:
            run(sys.executable, TOOLS / "unwrap_self.py", path, elf, capture_output=True)
        listed.append({"name": name, "source": str(path.relative_to(dump)), "elf": elf.name})
        print(f"{name}: {path.relative_to(dump)}")
    for copy, used in sorted(copies.items()):
        print(f"left out: {copy}, a copy of {used}")
    title_id = title_id_of(dump)
    eboot = inputs / "eboot.elf"
    data = bytearray(eboot.read_bytes())
    results = patch_elf(data, game_patches.definition(title_id, arguments.patches))
    eboot.write_bytes(data)
    for name, state in results:
        print(f"{title_id} patch {name}: {state}")
    (work / "title.json").write_text(json.dumps({"titleId": title_id, "modules": listed}, indent=2) + "\n")
    print(f"{title_id}: {len(listed)} files to translate, in {inputs}")
    return 1 if any(state.startswith("skipped") for _, state in results) else 0


def code_bytes(data):
    return sum(size for kind, flags, _, _, _, size, _, _ in program_headers(data) if kind == 1 and flags & 1)


def module_shards(data):
    """How many shards a module is translated in, from the bytes of code it loads."""
    return max(1, -(-code_bytes(data) // MODULE_SHARD_CODE))


def shard_functions(discovery, shards):
    """The instruction count of every function in each shard, from a discovery file, split as Lifter::Owns does."""
    with discovery.open("rb") as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
        magic, *_, functions, instructions = struct.unpack_from("<9Q", data)
        if magic != DISCOVERY_MAGIC:
            raise Failure(f"{discovery} is not a discovery file of this version")
        sizes, before, place = [[] for _ in range(shards)], 0, 72
        for _ in range(functions):
            count, = struct.unpack_from("<Q", data, place + 8)
            sizes[before * shards // instructions if instructions else 0].append(count)
            before += count
            place += 16 + 8 * count
    return sizes


class Load(collections.namedtuple("Load", "cost memory peak")):
    """What a translation job takes: its cost in instructions, a large function counting for more than its
    size, the bytes of memory it needs, and those it may need for a short time on top for its largest function."""

    @classmethod
    def of_functions(cls, sizes, code):
        return cls(sum(count + count * count / LARGE_FUNCTION for count in sizes), code * MEMORY_PER_CODE_BYTE,
                   min(max(sizes, default=0) * MEMORY_PER_LARGEST_INSTRUCTION, LARGEST_FUNCTION_MEMORY))

    @classmethod
    def of_code(cls, code):
        return cls(code / CODE_BYTES_PER_INSTRUCTION, code * MEMORY_PER_CODE_BYTE, 0)

    @classmethod
    def of_discovery(cls, code):
        return cls(math.inf, code * MEMORY_PER_DISCOVERED_BYTE, 0)


class Loads:
    """The load of each job. A shard has none before its discovery has ended."""

    def __init__(self, jobs):
        self.jobs, self.code, self.shards = jobs, {}, {}

    def of(self, name):
        command, environment = self.jobs[name]
        if command[0] not in self.code:
            self.code[command[0]] = code_bytes(Path(command[0]).read_bytes())
        code = self.code[command[0]]
        if "--discover" in command:
            return Load.of_discovery(code)
        if "APS5_TRANSLATOR_SHARD" not in environment:
            return Load.of_code(code)
        discovery = Path(environment["APS5_TRANSLATOR_DISCOVERY"])
        if not discovery.exists():
            return None
        index, shards = map(int, environment["APS5_TRANSLATOR_SHARD"].split("/"))
        if discovery not in self.shards:
            self.shards[discovery] = [Load.of_functions(sizes, code / shards) for sizes in shard_functions(discovery, shards)]
        return self.shards[discovery][index]


def next_job(names, running, loads, memory):
    """The costliest job that can start now and fits beside the running ones, or None."""
    ready = sorted(((load, name) for name in names if (load := loads.of(name)) is not None), key=lambda entry: -entry[0].cost)
    others = [loads.of(name) for name in running]

    def fits(load):
        together = [*others, load]
        return sum(each.memory for each in together) + max(each.peak for each in together) <= memory

    return next((name for load, name in ready if not running or fits(load)), None)


def installed_memory():
    return os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES")


def planned_split(work, shards):
    title = json.loads((work / "title.json").read_text())
    return {"shards": shards, "modules": {module["name"]: module_shards((work / "inputs" / module["elf"]).read_bytes()) for module in title["modules"][1:]}}


def translation_jobs(work, split):
    """name -> (translator arguments, translator environment), in the order they start. A module that
    already has its whole object is one job, whatever its split."""
    title = json.loads((work / "title.json").read_text())
    inputs, objects = work / "inputs", work / "objects"
    discoveries, translations = {}, {}

    def add(prefix, elf, shards, environment):
        discovery = f"{prefix}discovery"
        discoveries[discovery] = ([str(elf), str(objects / f"{discovery}.partial"), "--discover"], environment)
        for shard in range(shards):
            name = f"{prefix}shard{shard}"
            translations[name] = ([str(elf), str(objects / f"{name}.partial")],
                                  {**environment, "APS5_TRANSLATOR_SHARD": f"{shard}/{shards}", "APS5_TRANSLATOR_DISCOVERY": str(objects / f"{discovery}.bin")})

    for module in title["modules"][1:]:
        name, elf, environment = module["name"], inputs / module["elf"], {"APS5_TRANSLATOR_MODULE": module["name"]}
        shards = split["modules"].get(name, 1)
        if shards == 1 or (objects / f"{name}.o").exists():
            translations[name] = ([str(elf), str(objects / f"{name}.partial")], environment)
        else:
            add(f"{name}-", elf, shards, environment)
    add("", inputs / "eboot.elf", split["shards"], {})
    return {**discoveries, **translations}


def job_output(objects, name, command):
    return objects / (f"{name}.bin" if "--discover" in command else f"{name}.o")


def pending_jobs(jobs, objects):
    return [name for name, (command, _) in jobs.items() if not job_output(objects, name, command).exists()]


def translate(arguments):
    work = arguments.work.resolve()
    objects, logs = work / "objects", work / "logs"
    objects.mkdir(exist_ok=True)
    logs.mkdir(exist_ok=True)
    state = work / "translation.json"
    split = planned_split(work, arguments.shards)
    if state.exists():
        earlier = json.loads(state.read_text())
        if earlier["shards"] != split["shards"] and any(objects.glob("shard*.o")):
            raise Failure(f"{objects} holds shards of another split; remove them or pass the same --shards")
        for name, count in split["modules"].items():
            if earlier.get("modules", {}).get(name, count) != count and any(objects.glob(f"{name}-shard*.o")):
                raise Failure(f"{objects} holds shards of another split of {name}; remove {name}-*")
    state.write_text(json.dumps(split) + "\n")
    jobs = translation_jobs(work, split)
    names = pending_jobs(jobs, objects)
    translator = arguments.translator.resolve() / "aps5-translator"
    loads = Loads(jobs)
    memory = installed_memory() if arguments.memory_gb is None else arguments.memory_gb << 30
    running = {}

    def note(text):
        with (work / "translate-results.txt").open("a") as out:
            out.write(text + "\n")
        print(text, flush=True)

    def stop(*_):
        for process, *_ in running.values():
            process.kill()
        note(f"interrupted {time.strftime('%T')}")
        os._exit(130)

    def start(name):
        command, extra = jobs[name]
        environment = {key: value for key, value in os.environ.items() if not key.startswith("APS5_")}
        environment.update(TRANSLATOR_ENVIRONMENT, **extra)
        with (logs / f"{name}.log").open("w") as log:
            process = subprocess.Popen(["nice", "-n", "19", str(translator), *command], stdout=log, stderr=log, env=environment)
        running[process.pid] = (process, name, time.monotonic())

    def collect():
        pid, status, usage = os.wait4(-1, 0)
        process, name, began = running.pop(pid)
        process.returncode = code = os.waitstatus_to_exitcode(status)
        partial = objects / f"{name}.partial"
        if code == 0 and partial.exists():
            partial.rename(job_output(objects, name, jobs[name][0]))
        note(f"{name} exit {code} | {time.monotonic() - began:.0f} s real {usage.ru_utime + usage.ru_stime:.0f} s cpu | peak {usage.ru_maxrss / 2**30:.2f} GB | done {time.strftime('%T')}")
        return code == 0

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    began, good = time.monotonic(), True
    note(f"started {time.strftime('%F %T')}, at most {arguments.jobs} at once: {' '.join(names) or 'nothing left'}")
    while (names and good) or running:
        while names and good and len(running) < arguments.jobs:
            free = shutil.disk_usage(work).free / 2**30
            if free < arguments.min_free_gb:
                note(f"stopped: {free:.0f} GB free, fewer than {arguments.min_free_gb}")
                good = False
                break
            name = next_job(names, [running_name for _, running_name, _ in running.values()], loads, memory)
            if name is None:
                break
            names.remove(name)
            start(name)
        if running:
            good = collect() and good
    note(f"finished {time.strftime('%T')} after {time.monotonic() - began:.0f} s, {'all exit 0' if good else 'FAILED'}")
    return 0 if good else 1


def library_id(text):
    identifier = 0
    for character in text:
        identifier = identifier * 64 + NID_ALPHABET.index(character)
    return identifier


def library_names(data, wanted):
    """Library id -> name for a guest ELF's dynamic entries with the tag `wanted`."""
    headers = program_headers(data)
    dynamic = next((header for header in headers if header[0] == 2), None)
    if dynamic is None:
        return {}
    tags = [struct.unpack_from("<qQ", data, offset) for offset in range(dynamic[2], dynamic[2] + dynamic[5], 16)]
    table = next((value for tag, value in tags if tag == 5), None)
    if table is None:
        return {}
    strings = elf_file_offset(headers, table)

    def string(offset):
        start = strings + offset
        return data[start:data.index(b"\0", start)].decode()

    return {(value >> 48) & 0xFFFF: string(value & 0xFFFFFFFF) for tag, value in tags if tag == wanted}


def exported_libraries(data):
    """Names of the libraries a guest module exports (PS5 dynamic tag 0x61000047)."""
    return set(library_names(data, IMPORT_LIBRARY - 2).values())


def import_libraries(data):
    """NID -> names of the libraries a guest ELF imports it from (PS5 dynamic tag 0x61000049)."""
    names = library_names(data, IMPORT_LIBRARY)
    imports = collections.defaultdict(set)
    for match in re.finditer(rb"([A-Za-z0-9+-]{11})#([A-Za-z0-9+-]+)#([A-Za-z0-9+-]+)", data):
        identifier = library_id(match.group(2).decode())
        if identifier in names:
            imports[match.group(1).decode()].add(names[identifier])
    return imports


def guest_symbols(data):
    """The dynamic symbols of a guest ELF as (NID, library or None, info, section, value), and its
    relocations as (address, type, symbol, addend). Only a console executable names libraries."""
    headers = program_headers(data)
    dynamic = next((header for header in headers if header[0] == 2), None)
    if dynamic is None:
        return [], []
    tags = {}
    for offset in range(dynamic[2], dynamic[2] + dynamic[5], 16):
        tag, value = struct.unpack_from("<qQ", data, offset)
        if tag == 0:
            break
        tags.setdefault(tag, value)
    if 5 not in tags or 6 not in tags:
        return [], []
    strings, table = elf_file_offset(headers, tags[5]), elf_file_offset(headers, tags[6])
    libraries = {True: library_names(data, IMPORT_LIBRARY), False: library_names(data, IMPORT_LIBRARY - 2)}
    symbols = []
    for place in range(table, table + tags.get(SYMBOL_TABLE_SIZE, strings - table) // 24 * 24, 24):
        name, info, _, section, value, _ = struct.unpack_from("<IBBHQQ", data, place)
        parts = data[strings + name:data.index(b"\0", strings + name)].decode("latin-1").split("#")
        library = libraries[section == 0].get(library_id(parts[1]), "") if len(parts) == 3 else None
        symbols.append((parts[0], library, info, section, value))
    relocations = []
    for start, size in ((7, 8), (23, 2)):
        if start in tags and tags.get(size, 0):
            place = elf_file_offset(headers, tags[start])
            for offset, kind, symbol, addend in struct.iter_unpack("<QIIq", data[place:place + tags[size] // 24 * 24]):
                relocations.append((offset, kind, symbol, addend))
    return symbols, relocations


def image_begin(data):
    return min(vaddr for kind, flags, _, vaddr, _, _, _, _ in program_headers(data) if kind == 1 and flags) & ~0x3FFF


def program_imports(program, modules, unprovided):
    """What the modules import from the program itself: (module, offset of the slot in its image, offset
    in the program's image). An import that names its library binds to the program when the program
    exports the name under that library; one that names none, when nothing else has it."""
    symbols, _ = guest_symbols(program)
    exported = {}
    for name, library, info, section, value in symbols:
        if NID.fullmatch("_" + name) and 0 < section < 0xFF00 and info >> 4 in (1, 2) and info & 15 != THREAD_LOCAL:
            exported.setdefault((name, library), value - image_begin(program))
    bound = []
    for module, data in modules.items():
        symbols, relocations = guest_symbols(data) if exported else ([], [])
        for address, kind, index, addend in relocations:
            if kind not in SYMBOL_RELOCATIONS or not 0 < index < len(symbols):
                continue
            name, library, _, section, _ = symbols[index]
            if section == 0 and (name, library) in exported and (library is not None or "_" + name in unprovided):
                bound.append((module, address - image_begin(data), exported[name, library] + addend))
    return bound


def program_import_table(bound):
    """C source of the table from which the runtime fills the modules' slots for the program's exports."""
    if not bound:
        return ""
    images = [f"extern unsigned char aps5_module_{module}_image[];" for module in sorted({module for module, _, _ in bound})]
    rows = [f"    {{aps5_module_{module}_image + {slot:#x}, aps5_guest_image + {target:#x}}}," for module, slot, target in bound]
    return "\n".join(["extern unsigned char aps5_guest_image[];", *images, "const struct { void* slot; const void* value; } aps5_guest_program_imports[] = {", *rows, "};",
                      f"const unsigned long long aps5_guest_program_import_count = {len(bound)};", ""])


def exports_trie(library):
    listing = subprocess.run(["objdump", "--macho", "--exports-trie", str(library)], capture_output=True, text=True).stdout
    return {fields[1] for fields in (line.split() for line in listing.splitlines()) if len(fields) >= 2 and fields[0].startswith("0x")}


def shard_state(work):
    """(object name of the program or a module -> its files, names of the jobs whose object is missing)."""
    objects, state = work / "objects", work / "translation.json"
    title = json.loads((work / "title.json").read_text())
    if state.exists():
        split = {"modules": {}, **json.loads(state.read_text())}
    else:
        known = [path.stem[5:] for path in [*objects.glob("shard*.o"), *objects.glob("shard*.partial")]]
        split = {"shards": max((int(number) for number in known if number.isdigit()), default=-1) + 1, "modules": {}}
    jobs = translation_jobs(work, split)
    groups = {module["name"]: [] for module in title["modules"]}
    missing = []
    for name, (command, environment) in jobs.items():
        if "--discover" in command:
            continue
        path = job_output(objects, name, command)
        if path.exists():
            groups[environment.get("APS5_TRANSLATOR_MODULE", title["modules"][0]["name"])].append(path)
        else:
            missing.append(name)
    return {name: paths for name, paths in groups.items() if paths}, missing


def choose_providers(wanted, exported, expected):
    """Which libraries to link and which NIDs need a thunk to the library the guest names for them:
    the static link binds a name to the first library in its order that exports it."""
    exporters = collections.defaultdict(list)
    for library, names in exported.items():
        for name in names:
            exporters[name].append(library)
    named = {library for library in exported if any(library.stem in expected.get(name[1:], ()) for name in exported[library])}
    providers = [library for library in sorted(exported, key=lambda library: (library not in named, library.name)) if exported[library]]
    remaining = {name for name in wanted if not exporters.get(name)}
    thunks = {}
    for name in wanted - remaining:
        wanted_libraries = expected.get(name[1:], set())
        candidates = [library for library in exporters[name] if library.stem in wanted_libraries]
        if candidates and next(library for library in providers if library in exporters[name]).stem not in wanted_libraries:
            thunks[name] = candidates[0].stem
    return providers, remaining, thunks


def duplicate_exports(exports, libraries, expected):
    """Module -> the names it must keep to itself, for names several modules export: one program holds a
    name once. The module that exports the library an importer names keeps it, else the first by name."""
    owners = collections.defaultdict(list)
    for module in sorted(exports):
        for name in exports[module]:
            owners[name].append(module)
    hidden = collections.defaultdict(set)
    for name, modules in sorted(owners.items()):
        if len(modules) < 2:
            continue
        named = [module for module in modules if libraries.get(module, set()) & expected.get(name[1:], set())]
        if len(named) > 1:
            raise Failure(f"{name[1:]} is imported from {' and '.join(named)}, which both export it; one program cannot hold both")
        for module in modules:
            if module != (named[0] if named else modules[0]):
                hidden[module].add(name)
    return hidden


def nid_symbols(*options):
    return {name for name in output("nm", *options).split() if NID.fullmatch(name)}


def compile_source(source, *options):
    target = source.with_suffix(".o")
    run("clang", "-arch", "arm64", *options, "-c", source, "-o", target)
    return target


def engine_build(libs, build):
    """The configured engine build whose sources describe the exports of `libs`."""
    if build is None:
        parents = libs.resolve().parents
        build = parents[2] if len(parents) > 2 else libs
    build = build.resolve()
    if not (build / "CMakeCache.txt").is_file() or not (build / "build.ninja").is_file():
        raise Failure(f"{build} is no engine build made with Ninja; pass the build that made {libs} as --build")
    return build


def write_host_abi(target, build, jobs):
    run(sys.executable, TOOLS / "translator" / "host_abi.py", target, "--build", build, "--report", target.with_suffix(".txt"), "--jobs", jobs)


def host_abi(arguments):
    target = arguments.output.resolve()
    target.parent.mkdir(parents=True, exist_ok=True)
    write_host_abi(target, engine_build(arguments.libs, arguments.build), arguments.jobs)
    return 0


def link(arguments):
    work, translator = arguments.work.resolve(), arguments.translator.resolve()
    groups, missing = shard_state(work)
    if not groups:
        raise Failure(f"no objects in {work / 'objects'}")
    if missing and not arguments.incomplete:
        raise Failure(f"translations missing: {' '.join(missing)}; run translate again, or pass --incomplete to check the link alone")
    if arguments.host_abi is not None and not arguments.host_abi.is_file():
        raise Failure(f"no calling tables: {arguments.host_abi}")
    build = engine_build(arguments.libs, arguments.build) if arguments.host_abi is None else None
    out = work / "link"
    out.mkdir(exist_ok=True)
    title = json.loads((work / "title.json").read_text())
    expected, own_libraries, inputs = collections.defaultdict(set), {}, {}
    for module in title["modules"]:
        data = inputs[module["name"]] = (work / "inputs" / module["elf"]).read_bytes()
        own_libraries[module["name"]] = exported_libraries(data)
        for nid, libraries in import_libraries(data).items():
            expected[nid] |= libraries
    program = title["modules"][0]["name"]
    exports = {name: nid_symbols("-g", "-U", "-j", *paths) for name, paths in groups.items() if name != program}
    hidden = duplicate_exports(exports, own_libraries, expected)
    for module in hidden:
        names = out / f"{module}.private.txt"
        names.write_text("".join(name + "\n" for name in sorted(hidden[module])))
        joined = out / f"{module}.o"
        run("ld", "-r", "-arch", "arm64", *groups[module], "-unexported_symbols_list", names, "-o", joined)
        groups[module] = [joined]
        print(f"{module}: {len(hidden[module])} names another module also exports stay inside it")
    objects = [path for paths in groups.values() for path in paths]
    undefined = set(output("nm", "-u", "-j", *objects).split())
    defined = set(output("nm", "-g", "-U", "-j", *objects).split())
    wanted = {name for name in undefined - defined if NID.fullmatch(name)}
    exported = {library: exports_trie(library) & wanted for library in sorted(arguments.libs.resolve().glob("*.prx"))}
    providers, remaining, thunks = choose_providers(wanted, exported, expected)
    bound = program_imports(inputs[program], {name: inputs[name] for name in groups if name != program}, remaining)
    print(f"{len(wanted)} imported NIDs: {len(wanted) - len(remaining)} from {len(providers)} libraries, {len(remaining)} stubbed, {len(thunks)} through thunks to the library the guest names")
    (out / "stubbed.txt").write_text("".join(name[1:] + "\n" for name in sorted(remaining)))
    with (out / "stubs.c").open("w") as source:
        source.write("#include <stdio.h>\n#include <stdlib.h>\n")
        for index, name in enumerate(sorted(remaining)):
            source.write(f'void stub{index}(void) __asm__("{name}");\n')
            source.write(f'void stub{index}(void) {{ fprintf(stderr, "[native] missing import {name[1:]}\\n"); abort(); }}\n')
    (out / "thunks.s").write_text("\t.text\n" + "".join(THUNK.format(index=index, name=name[1:], symbol=name, library=library) for index, (name, library) in enumerate(sorted(thunks.items()))))
    (out / "resolver.c").write_text(RESOLVER)
    records = sorted(name[1:] for name in defined if name.startswith("_aps5_record_"))
    (out / "modules.c").write_text(link_native.module_table(records) + program_import_table(bound))
    print(f"{len(bound)} imports of the modules bound to the program's own exports")
    print(f"{len(records)} guest modules beside the program: {' '.join(name[len('aps5_record_'):] for name in records) or 'none'}")
    if build is None:
        shutil.copyfile(arguments.host_abi, out / "host_abi.c")
    else:
        write_host_abi(out / "host_abi.c", build, arguments.jobs)
    start, size = GUEST_WINDOW
    (out / "window.s").write_text(f"\t.zerofill __APS5WIN,__window,_aps5_guest_window,{size:#x},14\n")
    parts = [compile_source(out / "stubs.c"), compile_source(out / "thunks.s"), compile_source(out / "resolver.c", "-O2"), compile_source(out / "modules.c"), compile_source(out / "host_abi.c", "-O1"), compile_source(out / "window.s")]
    response = out / "objects.txt"
    response.write_text("".join(f"{path}\n" for path in [*objects, *parts]))
    lenient = ["-Wl,-undefined,dynamic_lookup"] if missing else []
    run("clang++", "-arch", "arm64", "-Wl,-filelist," + str(response), f"-Wl,-segaddr,__APS5WIN,{start:#x}", "-Wl,-segprot,__APS5WIN,---,---", *lenient,
        translator / "libaps5-translator-runtime.a", *providers, "-Wl,-rpath,@executable_path/libs", "-o", out / "eboot")
    sign(out / "eboot")
    (out / "state.json").write_text(json.dumps({"missing": missing}) + "\n")
    print(f"{out / 'eboot'}: linked" + (f", NOT RUNNABLE: {' '.join(missing)} missing" if missing else ""))
    return 0


def bundle(arguments):
    work, dump, app = arguments.work.resolve(), arguments.dump.resolve(), arguments.bundle
    program = work / "link" / "eboot"
    if not program.is_file():
        raise Failure(f"no linked program: {program}")
    if app.suffix != ".app":
        raise Failure(f"the bundle name must end in .app: {app}")
    missing = json.loads((work / "link" / "state.json").read_text())["missing"]
    libraries = sorted(arguments.libs.resolve().glob("*.prx")) + sorted(arguments.libs.resolve().glob("*.dylib"))
    if not libraries:
        raise Failure(f"no prx libraries in {arguments.libs}")
    title_id, name, version = package_macos_app.title_metadata(dump)
    identifier = "org.anyps5." + "".join(character for character in title_id.lower() if character.isalnum())
    minimum = minimum_macos.configured_minimum()
    if app.exists():
        shutil.rmtree(app)
    macos, resources = app / "Contents" / "MacOS", app / "Contents" / "Resources"
    (macos / "libs").mkdir(parents=True)
    (resources / "game").mkdir(parents=True)
    shutil.copy2(program, macos / "eboot")
    for library in libraries:
        run("cp", "-c", library, macos / "libs" / library.name)
    for path in [macos / "eboot", *sorted((macos / "libs").iterdir())]:
        if subprocess.run(["codesign", "--verify", "--strict", str(path)], capture_output=True).returncode != 0:
            sign(path)
    if arguments.copy_game:
        shutil.copytree(dump, resources / "game" / "app0", ignore=lambda folder, names: [name for name in names if name.casefold() == "fakelib"])
    else:
        (resources / "game" / "app0").symlink_to(dump)
    (macos / "app0").symlink_to(Path("..") / "Resources" / "game" / "app0")
    launch = macos / "launch"
    launch.write_text(LAUNCH_INCOMPLETE.format(missing=" ".join(missing)) if missing else LAUNCH.format(identifier=identifier, title_id=title_id, minimum=minimum[0]))
    launch.chmod(0o755)
    info = {"CFBundleName": name, "CFBundleDisplayName": name, "CFBundleIdentifier": identifier, "CFBundleExecutable": "launch", "CFBundlePackageType": "APPL",
            "CFBundleShortVersionString": version, "CFBundleVersion": version, "LSMinimumSystemVersion": minimum_macos.version_text(minimum),
            "LSArchitecturePriority": ["arm64"], "LSApplicationCategoryType": "public.app-category.games", "NSHighResolutionCapable": True}
    icon = package_macos_app.make_icon(dump / "sce_sys" / "icon0.png", resources)
    if icon is not None:
        info["CFBundleIconFile"] = icon
    with (app / "Contents" / "Info.plist").open("wb") as file:
        plistlib.dump(info, file)
    print(f"{app}: {name} ({identifier}), arm64, {len(libraries)} libraries" + (", NOT RUNNABLE" if missing else ""))
    return 0


def dependencies(path):
    return [line.split()[0] for line in output("otool", "-arch", "arm64", "-L", path).splitlines()[1:] if line.strip()]


def loaded_libraries(path):
    """What `path` loads: otool -L also lists a library's own install name, which nothing has to provide."""
    own = output("otool", "-arch", "arm64", "-D", path).splitlines()[1:]
    return [dependency for dependency in dependencies(path) if dependency not in own]


def exported_names(path):
    listing = output("dyld_info", "-arch", "arm64", "-exports", path)
    names = {match[1] for match in re.finditer(r"^\s*(?:0x[0-9A-Fa-f]+|\[re-export\])\s+(\S+)", listing, re.M)}
    return names, set(re.findall(r"^\s*\[re-export\]\s+(\S+)\s+\(from ([^)]+)\)", listing, re.M))


def imported_names(path):
    found = set()
    for line in output("dyld_info", "-arch", "arm64", "-imports", path).splitlines():
        match = re.match(r"^\s*0x[0-9A-Fa-f]+\s+(\S+)\s+(.*)$", line)
        if match:
            source = re.search(r"\(from ([^)]+)\)", match[2])
            found.add((match[1], source[1] if source else "?"))
    return found


def missing_names(imports, exports, forwards):
    """(file, name, source) for each name a file imports from another file of the set that does not
    export it; a name a file only passes on from a file that lacks it counts as not exported."""
    stems = collections.defaultdict(list)
    for name in exports:
        stems[name.rsplit(".", 1)[0]].append(name)

    def sources(source):
        return [source] if source in exports else stems.get(source, [])

    exports = {name: set(names) for name, names in exports.items()}
    for name, passed in forwards.items():
        for symbol, source in passed:
            candidates = sources(source)
            if candidates and not any(symbol in exports[candidate] for candidate in candidates):
                exports[name].discard(symbol)
    return sorted((name, symbol, source) for name, wanted in imports.items() for symbol, source in wanted
                  if sources(source) and not any(symbol in exports[candidate] for candidate in sources(source)))


def check(arguments):
    macos = arguments.bundle.resolve() / "Contents" / "MacOS"
    paths = {path.name: path for path in [macos / "eboot", *sorted((macos / "libs").iterdir())]}
    problems = []
    for name, path in paths.items():
        if "arm64" not in output("lipo", "-archs", path).split():
            problems.append(f"{name}: not arm64")
            continue
        if subprocess.run(["codesign", "--verify", "--strict", str(path)], capture_output=True).returncode != 0:
            problems.append(f"{name}: signature not valid")
        for dependency in loaded_libraries(path):
            if dependency.startswith("@rpath/") and dependency[7:] not in paths:
                problems.append(f"{name}: needs {dependency}, not in the bundle")
            elif dependency.startswith("/") and not dependency.startswith(SYSTEM_PREFIXES):
                problems.append(f"{name}: needs {dependency}, outside the bundle")
    if not any(problem.endswith("not arm64") for problem in problems):
        exports, forwards = {}, {}
        for name, path in paths.items():
            exports[name], forwards[name] = exported_names(path)
        imports = {name: imported_names(path) for name, path in paths.items()}
        problems.extend(f"{name}: needs {symbol} from {source}, which does not export it" for name, symbol, source in missing_names(imports, exports, forwards))
        print(f"{sum(len(wanted) for wanted in imports.values())} imports read")
    if not (macos / "app0" / "sce_sys" / "param.json").exists():
        problems.append("the game data is not reachable through Contents/MacOS/app0")
    print(f"{len(paths)} programs and libraries checked")
    print("\n".join(problems) if problems else "no problem found")
    return 1 if problems else 0


def stage_translator(arguments):
    import output_version
    source, out = arguments.translator.resolve(), arguments.output.resolve()
    try:
        build = output_version.Build(source)
        output = output_version.toolkit_text(output_version.Record.read(build.root), output_version.inputs_of(build))
    except output_version.Failure as failure:
        raise Failure(f"nothing says what the translator's output is: {failure}") from failure
    (out / "lib").mkdir(parents=True, exist_ok=True)
    program = out / "aps5-translator"
    shutil.copy2(source / "aps5-translator", program)
    shutil.copy2(source / "libaps5-translator-runtime.a", out / "libaps5-translator-runtime.a")
    (out / "output.txt").write_text(output, encoding="utf-8")
    queue, staged = [(program, "@loader_path/lib/")], {}
    while queue:
        binary, prefix = queue.pop()
        for dependency in dependencies(binary):
            if dependency.startswith(SYSTEM_PREFIXES) or dependency.startswith("@loader_path/"):
                continue
            origin = Path(dependency.replace("@rpath", str(binary.parent))) if dependency.startswith("@") else Path(dependency)
            name = origin.name
            if name not in staged:
                if not origin.is_file():
                    raise Failure(f"{binary.name} loads {dependency}, which is not on this Mac")
                staged[name] = out / "lib" / name
                shutil.copy2(origin.resolve(), staged[name])
                staged[name].chmod(0o644)
                run("install_name_tool", "-id", f"@loader_path/{name}", staged[name], capture_output=True)
                queue.append((staged[name], "@loader_path/"))
            run("install_name_tool", "-change", dependency, prefix + name, binary, capture_output=True)
    for path in [*staged.values(), program]:
        sign(path)
    left = [dependency for path in [program, *staged.values()] for dependency in dependencies(path) if not dependency.startswith(SYSTEM_PREFIXES) and not dependency.startswith("@loader_path/")]
    if left:
        raise Failure(f"still loaded from outside: {' '.join(left)}")
    if subprocess.run([str(program)], capture_output=True).returncode != 2:
        raise Failure(f"{program} does not start")
    print(f"{out}: aps5-translator with {len(staged)} libraries beside it: {' '.join(sorted(staged)) or 'none'}")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    steps = parser.add_subparsers(dest="step", required=True)
    step = steps.add_parser("prepare")
    step.add_argument("--dump", required=True, type=Path)
    step.add_argument("--work", required=True, type=Path)
    step.add_argument("--patches", type=Path, default=game_patches.PATCHES)
    step.set_defaults(action=prepare)
    step = steps.add_parser("translate")
    step.add_argument("--work", required=True, type=Path)
    step.add_argument("--translator", required=True, type=Path)
    step.add_argument("--jobs", type=int, default=4)
    step.add_argument("--shards", type=int, default=EBOOT_SHARDS)
    step.add_argument("--memory-gb", type=int, help="memory the jobs may need together, by default what the Mac has")
    step.add_argument("--min-free-gb", type=int, default=30, help="start no further job when the work folder's disk has less free")
    step.set_defaults(action=translate)
    step = steps.add_parser("link")
    step.add_argument("--work", required=True, type=Path)
    step.add_argument("--libs", required=True, type=Path)
    step.add_argument("--translator", required=True, type=Path)
    calls = step.add_mutually_exclusive_group()
    calls.add_argument("--build", type=Path, help="the engine build that made --libs, when --libs is not inside it")
    calls.add_argument("--host-abi", type=Path, help="the calling tables host-abi wrote for --libs; no engine build is needed then")
    step.add_argument("--jobs", type=int, default=4, help="engine sources compiled at once to learn how to call them")
    step.add_argument("--incomplete", action="store_true", help="link although translations are missing; the result does not run")
    step.set_defaults(action=link)
    step = steps.add_parser("bundle")
    step.add_argument("--work", required=True, type=Path)
    step.add_argument("--libs", required=True, type=Path)
    step.add_argument("--dump", required=True, type=Path)
    step.add_argument("--copy-game", action="store_true", help="copy the game data into the bundle instead of linking to the dump")
    step.add_argument("bundle", type=Path)
    step.set_defaults(action=bundle)
    step = steps.add_parser("check")
    step.add_argument("bundle", type=Path)
    step.set_defaults(action=check)
    step = steps.add_parser("stage-translator")
    step.add_argument("--translator", required=True, type=Path)
    step.add_argument("output", type=Path)
    step.set_defaults(action=stage_translator)
    step = steps.add_parser("host-abi")
    step.add_argument("--libs", required=True, type=Path)
    step.add_argument("--build", type=Path, help="the engine build that made --libs, when --libs is not inside it")
    step.add_argument("--jobs", type=int, default=4, help="engine sources compiled at once")
    step.add_argument("output", type=Path)
    step.set_defaults(action=host_abi)
    arguments = parser.parse_args()
    try:
        return arguments.action(arguments)
    except Failure as failure:
        print(f"package_native_title: {failure}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as failure:
        detail = (failure.stderr or b"").decode() if isinstance(failure.stderr, bytes) else (failure.stderr or "")
        print(f"package_native_title: {' '.join(map(str, failure.cmd[:3]))} ... failed with exit {failure.returncode}\n{detail}".rstrip(), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
