"""Links translated shard objects into one arm64 executable against arm64 engine libraries.

    python3 tools/translator/link_native.py --objects <dir of shard*.o> --libs <arm64 patched prx dir> \\
        --translator <build-translator> --output <eboot>

Each imported NID binds to the library whose export trie has it; NIDs no library exports are linked
to stubs that name the NID and abort."""
import argparse
import re
import subprocess
from pathlib import Path

LLVM = Path("/opt/homebrew/opt/llvm/bin")
NID = re.compile(r"_[A-Za-z0-9+-]{11}")


def exports(library):
    listing = subprocess.run([str(LLVM / "llvm-objdump"), "--macho", "--exports-trie", str(library)], capture_output=True, text=True).stdout
    return {fields[1] for fields in (line.split() for line in listing.splitlines()) if len(fields) >= 2 and fields[0].startswith("0x")}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--objects", required=True, type=Path)
    parser.add_argument("--libs", required=True, type=Path)
    parser.add_argument("--translator", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--guest-window", default="0x7000000000:0x8c00000000",
                        help="start:size of a zerofill segment (__APS5WIN) that keeps host mappings out of the guest window until libc's arena takes it over; empty for none")
    arguments = parser.parse_args()
    objects = sorted(arguments.objects.glob("shard*.o")) or sorted(arguments.objects.glob("*.o"))
    undefined = set(subprocess.run([str(LLVM / "llvm-nm"), "-u", "--format=just-symbols", *map(str, objects)], capture_output=True, text=True, check=True).stdout.split())
    defined = set(subprocess.run([str(LLVM / "llvm-nm"), "--defined-only", "-g", "--format=just-symbols", *map(str, objects)], capture_output=True, text=True, check=True).stdout.split())
    wanted = {name for name in undefined - defined if NID.fullmatch(name)}
    providers = []
    remaining = set(wanted)
    for library in sorted(arguments.libs.glob("*.prx")):
        found = exports(library) & remaining
        if found:
            providers.append(library)
            remaining -= found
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
    window = []
    if arguments.guest_window:
        start, size = (int(value, 0) for value in arguments.guest_window.split(":"))
        (work / "window.s").write_text(f"\t.zerofill __APS5WIN,__window,_aps5_guest_window,{size:#x},14\n")
        subprocess.run(["clang", "-arch", "arm64", "-c", str(work / "window.s"), "-o", str(work / "window.o")], check=True)
        window = [str(work / "window.o"), f"-Wl,-segaddr,__APS5WIN,{start:#x}", "-Wl,-segprot,__APS5WIN,---,---"]
    subprocess.run(["clang++", "-arch", "arm64", *map(str, objects), str(work / "stubs.o"), *window, str(arguments.translator / "libaps5-translator-runtime.a"), *map(str, providers),
                    "-Wl,-rpath,@executable_path/libs", "-o", str(arguments.output)], check=True)
    print(f"{arguments.output}: linked")


if __name__ == "__main__":
    main()
