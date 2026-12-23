"""Links translated shard objects into one arm64 executable against arm64 engine libraries.

    python3 tools/translator/link_native.py --objects <dir of shard*.o> --libs <arm64 patched prx dir> \\
        --translator <build-translator> --output <eboot>

Each imported NID binds to the library whose export trie has it; NIDs no library exports are linked
to stubs that name the NID and abort."""
import argparse
import collections
import re
import struct
import subprocess
from pathlib import Path

LLVM = Path("/opt/homebrew/opt/llvm/bin")
NID = re.compile(r"_[A-Za-z0-9+-]{11}")


def exports(library):
    listing = subprocess.run([str(LLVM / "llvm-objdump"), "--macho", "--exports-trie", str(library)], capture_output=True, text=True).stdout
    return {fields[1] for fields in (line.split() for line in listing.splitlines()) if len(fields) >= 2 and fields[0].startswith("0x")}


ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-"


def import_libraries(elf):
    """NID -> names of the libraries the guest imports it from (PS5 dynamic tag 0x61000049)."""
    data = elf.read_bytes()
    phoff, = struct.unpack_from("<Q", data, 32)
    phnum, = struct.unpack_from("<H", data, 56)
    segments = [struct.unpack_from("<IIQQQQQQ", data, phoff + index * 56) for index in range(phnum)]
    dynamic = next(segment for segment in segments if segment[0] == 2)
    tags = [struct.unpack_from("<qQ", data, offset) for offset in range(dynamic[2], dynamic[2] + dynamic[5], 16)]

    def file_offset(address):
        for kind, _, offset, vaddr, _, size, _, _ in segments:
            if kind == 1 and vaddr <= address < vaddr + size:
                return offset + address - vaddr
        raise SystemExit(f"address {address:#x} is in no segment")

    strings = file_offset(next(value for tag, value in tags if tag == 5))

    def string(offset):
        start = strings + offset
        return data[start:data.index(b"\0", start)].decode()

    names = {(value >> 48) & 0xffff: string(value & 0xffffffff) for tag, value in tags if tag == 0x61000049}
    imports = collections.defaultdict(set)
    for match in re.finditer(rb"([A-Za-z0-9+-]{11})#([A-Za-z0-9+-]+)#([A-Za-z0-9+-]+)", data):
        identifier = 0
        for character in match.group(2).decode():
            identifier = identifier * 64 + ALPHABET.index(character)
        if identifier in names:
            imports[match.group(1).decode()].add(names[identifier])
    return imports


def write_thunks(choices, path):
    """A thunk per NID that the link order would bind to another library: it looks the symbol up in
    the right library on first use and jumps to it with the arguments untouched."""
    with path.open("w") as out:
        out.write("\t.text\n")
        for index, (nid, library) in enumerate(sorted(choices.items())):
            out.write(f'''\t.data\n\t.p2align 3\nslot{index}:\n\t.quad 0\nname{index}:\n\t.asciz "{nid[1:]}"\nlibrary{index}:\n\t.asciz "@rpath/{library}.prx"\n\t.text\n\t.p2align 2\n\t.globl "{nid}"\n"{nid}":\n\tadrp x16, slot{index}@PAGE\n\tldr x16, [x16, slot{index}@PAGEOFF]\n\tcbz x16, 1f\n\tbr x16\n1:\n\tstp x29, x30, [sp, #-224]!\n\tmov x29, sp\n\tstp x0, x1, [sp, #16]\n\tstp x2, x3, [sp, #32]\n\tstp x4, x5, [sp, #48]\n\tstp x6, x7, [sp, #64]\n\tstr x8, [sp, #80]\n\tstp q0, q1, [sp, #96]\n\tstp q2, q3, [sp, #128]\n\tstp q4, q5, [sp, #160]\n\tstp q6, q7, [sp, #192]\n\tadrp x0, library{index}@PAGE\n\tadd x0, x0, library{index}@PAGEOFF\n\tadrp x1, name{index}@PAGE\n\tadd x1, x1, name{index}@PAGEOFF\n\tbl _aps5_link_resolve\n\tadrp x16, slot{index}@PAGE\n\tstr x0, [x16, slot{index}@PAGEOFF]\n\tmov x16, x0\n\tldp x0, x1, [sp, #16]\n\tldp x2, x3, [sp, #32]\n\tldp x4, x5, [sp, #48]\n\tldp x6, x7, [sp, #64]\n\tldr x8, [sp, #80]\n\tldp q0, q1, [sp, #96]\n\tldp q2, q3, [sp, #128]\n\tldp q4, q5, [sp, #160]\n\tldp q6, q7, [sp, #192]\n\tldp x29, x30, [sp], #224\n\tbr x16\n''')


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


def module_table(records):
    """C source of the tables the runtime reads the linked guest modules and what each one needs from,
    for the records (aps5_record_<module>) the translated modules define."""
    lines = []
    if records:
        dependencies = [f"aps5_module_{name.removeprefix('aps5_record_')}_dependencies" for name in records]
        lines += [f"extern const char {name}[];" for name in ["aps5_guest_dependencies", *records, *dependencies]]
        lines += ["const void* const aps5_guest_program_dependencies = aps5_guest_dependencies;",
                  "const void* const aps5_guest_module_dependencies[] = {" + ", ".join(dependencies) + "};",
                  "const void* const aps5_guest_modules[] = {" + ", ".join(records) + "};"]
    return "\n".join([*lines, f"const unsigned long long aps5_guest_module_count = {len(records)};", ""])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--objects", required=True, type=Path)
    parser.add_argument("--libs", required=True, type=Path)
    parser.add_argument("--translator", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--elf", type=Path, help="the translated guest ELF: imports bind to the library it names for them")
    parser.add_argument("--module", type=Path, action="append", default=[],
                        help="a bundled guest module translated with APS5_TRANSLATOR_MODULE: its exports win over the libraries'")
    parser.add_argument("--guest-window", default="0x7000000000:0x8c00000000",
                        help="start:size of a zerofill segment (__APS5WIN) that keeps host mappings out of the guest window until libc's arena takes it over; empty for none")
    arguments = parser.parse_args()
    objects = (sorted(arguments.objects.glob("shard*.o")) or sorted(arguments.objects.glob("*.o"))) + arguments.module
    undefined = set(subprocess.run([str(LLVM / "llvm-nm"), "-u", "--format=just-symbols", *map(str, objects)], capture_output=True, text=True, check=True).stdout.split())
    defined = set(subprocess.run([str(LLVM / "llvm-nm"), "--defined-only", "-g", "--format=just-symbols", *map(str, objects)], capture_output=True, text=True, check=True).stdout.split())
    wanted = {name for name in undefined - defined if NID.fullmatch(name)}
    expected = import_libraries(arguments.elf) if arguments.elf else {}
    exported = {library: exports(library) & wanted for library in sorted(arguments.libs.glob("*.prx"))}
    exporters = collections.defaultdict(list)
    for library, names in exported.items():
        for name in names:
            exporters[name].append(library)
    named = {library for library in exported if any(library.stem in expected.get(name[1:], ()) for name in exported[library])}
    order = sorted(exported, key=lambda library: (library not in named, library.name))
    providers = [library for library in order if exported[library]]
    remaining = {name for name in wanted if not exporters.get(name)}
    thunks = {}
    for name in wanted - remaining:
        wanted_libraries = expected.get(name[1:], set())
        candidates = [library for library in exporters[name] if library.stem in wanted_libraries]
        if not candidates:
            continue
        first = next(library for library in providers if library in exporters[name])
        if first.stem not in wanted_libraries:
            thunks[name] = candidates[0].stem
    if thunks:
        print(f"{len(thunks)} imports exported by an earlier library get thunks to their own library")
    print(f"{len(wanted)} imported NIDs: {len(wanted) - len(remaining)} from {len(providers)} libraries, {len(remaining)} stubbed")
    work = arguments.output.parent
    stubs = work / "stubs.c"
    with stubs.open("w") as out:
        out.write("#include <stdio.h>\n#include <stdlib.h>\n")
        for index, name in enumerate(sorted(remaining)):
            out.write(f'void stub{index}(void) __asm__("{name}");\n')
            out.write(f'void stub{index}(void) {{ fprintf(stderr, "[native] missing import {name[1:]}\\n"); abort(); }}\n')
    (work / "stubbed.txt").write_text("".join(name[1:] + "\n" for name in sorted(remaining)))
    subprocess.run(["clang", "-arch", "arm64", "-c", str(stubs), "-o", str(work / "stubs.o")], check=True)
    write_thunks(thunks, work / "thunks.s")
    (work / "resolver.c").write_text(RESOLVER)
    subprocess.run(["clang", "-arch", "arm64", "-c", str(work / "thunks.s"), "-o", str(work / "thunks.o")], check=True)
    subprocess.run(["clang", "-arch", "arm64", "-O2", "-c", str(work / "resolver.c"), "-o", str(work / "resolver.o")], check=True)
    records = sorted(name[1:] for name in defined if name.startswith("_aps5_record_"))
    (work / "modules.c").write_text(module_table(records))
    subprocess.run(["clang", "-arch", "arm64", "-c", str(work / "modules.c"), "-o", str(work / "modules.o")], check=True)
    if records:
        print(f"{len(records)} guest modules: {' '.join(name[len('aps5_record_'):] for name in records)}")
    window = []
    if arguments.guest_window:
        start, size = (int(value, 0) for value in arguments.guest_window.split(":"))
        (work / "window.s").write_text(f"\t.zerofill __APS5WIN,__window,_aps5_guest_window,{size:#x},14\n")
        subprocess.run(["clang", "-arch", "arm64", "-c", str(work / "window.s"), "-o", str(work / "window.o")], check=True)
        window = [str(work / "window.o"), f"-Wl,-segaddr,__APS5WIN,{start:#x}", "-Wl,-segprot,__APS5WIN,---,---"]
    subprocess.run(["clang++", "-arch", "arm64", *map(str, objects), str(work / "stubs.o"), str(work / "thunks.o"), str(work / "resolver.o"), str(work / "modules.o"), *window, str(arguments.translator / "libaps5-translator-runtime.a"), *map(str, providers),
                    "-Wl,-rpath,@executable_path/libs", "-o", str(arguments.output)], check=True)
    print(f"{arguments.output}: linked")


if __name__ == "__main__":
    main()
