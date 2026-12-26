"""Translates the macOS fixtures to native arm64 and runs them without Rosetta.

usage: run_native_fixtures.py <build-translator> <arm64 libs directory> [work directory]

vector-smoke and x87-string-smoke expect the exit code and output of the same source on an x86-64 CPU.
After a change to one of them, build it with clang -arch x86_64 -O0, its flags below and -DMAIN_WRAPPER,
and run it to get the new values. Rosetta (macOS 26) miscomputes some optimized AVX sequences, so the
reference is built without optimization.

The run ends with "Native fixtures: <passed>/<run>", which the translator's CI job and the fork's
progress page read."""
import argparse, contextlib, io, json, os, pathlib, re, shutil, struct, subprocess, sys, tempfile
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
FIXTURES = HERE.parents[2] / "core/relinker/relinker/tests/macos"
sys.path.insert(0, str(FIXTURES))
sys.path.insert(0, str(HERE.parents[1]))

import guesttools
from nid import nid
from import_fixture import fixture as import_fixture
import package_native_title


PT_LOAD, PT_GNU_STACK, PT_OS_PROCPARAM = 1, 0x6474e551, 0x61000001
VECTOR_FLAGS = ["-mavx2", "-mfma", "-mbmi", "-mbmi2", "-mlzcnt", "-mpopcnt"]


def compiled(source, flags=()):
    def build(directory):
        compiled_guest(directory, source, flags)
    return build


def compiled_guest(directory, source, flags):
    guesttools.compile(str(HERE / source), str(directory / "main.o"), extra=[*(["-x", "c"] if source.endswith(".c") else ["-std=c++20"]), *flags])
    names = guesttools.symbols(str(directory / "main.o"), "-u")
    guesttools.nidify(str(directory / "main.o"), str(directory / "main.nid.o"))
    guesttools.stub_library(names, str(directory / "libc.prx"), "libc.prx")
    guesttools.link_executable([str(directory / "main.nid.o")], [str(directory / "libc.prx")], str(directory / "eboot.elf"))


MODULE_START = {"bdeep": ("DEEP", [], ""), "afirst": ("FIRST", ["bdeep"], ""), "helper": ("HELPER", [], ""), "plugin": ("PLUGIN", ["helper"], "Media"), "slow": ("SLOW", [], "")}


def module_start(directory):
    source = str(HERE / "module_start_smoke.c")

    def compile_part(name, flags, keep):
        guesttools.compile(source, str(directory / f"{name}.o"), pic=True, extra=["-x", "c", *flags])
        names = guesttools.symbols(str(directory / f"{name}.o"), "-u")
        guesttools.nidify(str(directory / f"{name}.o"), str(directory / f"{name}.nid.o"), keep=(keep,))
        (directory / f"{name}-stubs").mkdir()
        guesttools.stub_library(names, str(directory / f"{name}-stubs" / "libc.prx"), "libc.prx")
        return str(directory / f"{name}.nid.o"), str(directory / f"{name}-stubs" / "libc.prx")

    for name, (role, needed, folder) in MODULE_START.items():
        part, stubs = compile_part(name, [f"-D{role}"], "_init")
        guesttools.link_module([part], [*[str(directory / f"{other}.elf") for other in needed], stubs], str(directory / f"{name}.elf"), f"{name}.prx")
        (directory / "app0" / folder).mkdir(parents=True, exist_ok=True)
        shutil.copy2(directory / f"{name}.elf", directory / "app0" / folder / f"{name}.prx")
    part, stubs = compile_part("main", [], "_start")
    guesttools.link_executable([part], [str(directory / "afirst.elf"), stubs], str(directory / "eboot.elf"))


def compiled_with_heap(source):
    def build(directory):
        compiled_guest(directory, source, ())
        add_process_parameters(directory / "eboot.elf")
    return build


def program_headers(data):
    start, count = struct.unpack_from("<Q", data, 32)[0], struct.unpack_from("<H", data, 56)[0]
    return {start + 56 * index: struct.unpack_from("<IIQQQQQQ", data, start + 56 * index) for index in range(count)}


def add_process_parameters(path):
    """Points a program header at the parameters of guest_heap.hpp, as a console executable has. libc's
    allocator reads them at its first call."""
    data = bytearray(path.read_bytes())
    headers = program_headers(data)
    offset = data.index(struct.pack("<QI", 0x40, 0x4942524f))
    address = next(vaddr + offset - at for kind, _, at, vaddr, _, size, _, _ in headers.values() if kind == PT_LOAD and at <= offset < at + size)
    spare = next(at for at, header in headers.items() if header[0] == PT_GNU_STACK)
    struct.pack_into("<IIQQQQQQ", data, spare, PT_OS_PROCPARAM, 4, offset, address, address, 0x40, 0x40, 8)
    path.write_bytes(data)


def add_unmapped_segment(path):
    """Gives the ELF a last PT_LOAD without access, as a console executable has for its linking data. It is
    not part of the native image, so what follows the image in memory lies at its addresses."""
    data = bytearray(path.read_bytes())
    headers = program_headers(data)
    end = max(vaddr + size for kind, _, _, vaddr, _, _, size, _ in headers.values() if kind == PT_LOAD)
    spare = next(at for at, header in headers.items() if header[0] == PT_GNU_STACK)
    struct.pack_into("<IIQQQQQQ", data, spare, PT_LOAD, 0, 0, (end + 0x3fff) & ~0x3fff, 0, 0, 0x200000, 0x4000)
    path.write_bytes(data)


MODULE_UNWIND = {"thrower": "THROWER", "jumper": "JUMPER"}


def module_unwind(directory):
    source = str(HERE / "module_unwind_smoke.cpp")
    needed = []
    for name, flags in [*((name, [f"-D{role}"]) for name, role in MODULE_UNWIND.items()), ("main", [])]:
        guesttools.compile(source, str(directory / f"{name}.o"), pic=name != "main", extra=["-std=c++20", *flags])
        names = guesttools.symbols(str(directory / f"{name}.o"), "-u")
        guesttools.nidify(str(directory / f"{name}.o"), str(directory / f"{name}.nid.o"))
        (directory / f"{name}-stubs").mkdir()
        guesttools.stub_library(names, str(directory / f"{name}-stubs" / "libc.prx"), "libc.prx")
        stubs = str(directory / f"{name}-stubs" / "libc.prx")
        if name == "main":
            guesttools.link_executable([str(directory / "main.nid.o")], [*needed, stubs], str(directory / "eboot.elf"))
        else:
            guesttools.link_module([str(directory / f"{name}.nid.o")], [stubs], str(directory / f"{name}.elf"), f"{name}.prx")
            needed.append(str(directory / f"{name}.elf"))
    for name in ("eboot", *MODULE_UNWIND):
        add_unmapped_segment(directory / f"{name}.elf")


PROGRAM_EXPORTS = {"caller": "MODULE"}


def program_exports(directory):
    source = str(HERE / "program_exports_smoke.c")
    for name, flags in (("caller", ["-DMODULE"]), ("main", [])):
        guesttools.compile(source, str(directory / f"{name}.o"), pic=name != "main", extra=["-x", "c", *flags])
        guesttools.nidify(str(directory / f"{name}.o"), str(directory / f"{name}.nid.o"))
    guesttools.stub_library(["exit"], str(directory / "libc.prx"), "libc.prx")
    guesttools.link_module([str(directory / "caller.nid.o")], [], str(directory / "caller.elf"), "caller.prx")
    guesttools.link_executable([str(directory / "main.nid.o")], [str(directory / "caller.elf"), str(directory / "libc.prx")], str(directory / "eboot.elf"))


LINKED_MODULES = {"module-start": MODULE_START, "module-unwind": MODULE_UNWIND, "reserved-window": {}}
PACKAGED = {"module-start-packaged": MODULE_START, "program-exports-packaged": PROGRAM_EXPORTS}


def package(build, directory, table):
    """Translates and links the fixture with the steps that package a title, the larger modules in
    parts; `table` stands for the host call plans, which take minutes to write for the whole
    engine."""
    work = directory / "package"
    (work / "inputs").mkdir(parents=True)
    modules = [{"name": name, "elf": f"{name}.elf"} for name in ("eboot", *PACKAGED[directory.name])]
    for module in modules:
        shutil.copy2(directory / module["elf"], work / "inputs")
    (work / "title.json").write_text(json.dumps({"titleId": "FIXTURE", "modules": modules}))

    steps = io.StringIO()
    with mock.patch.object(package_native_title, "MODULE_SHARD_CODE", 64), contextlib.redirect_stdout(steps):
        if package_native_title.translate(argparse.Namespace(work=work, translator=build, jobs=2, shards=2, min_free_gb=1, memory_gb=None)) != 0:
            return f"translation failed: {steps.getvalue()[-300:]}"
        if not any((work / "objects").glob("*-shard1.o")):
            return "no module was translated in parts"
        try:
            package_native_title.link(argparse.Namespace(work=work, libs=directory / "libs", translator=build, build=None, host_abi=table.with_suffix(".c"), jobs=2, incomplete=False))
        except (package_native_title.Failure, subprocess.CalledProcessError) as error:
            return f"link failed: {error}"
    shutil.copy2(work / "link" / "eboot", directory / "eboot")
    return None


def link_modules(build, directory, table):
    objects = []
    for name in LINKED_MODULES[directory.name]:
        translated = subprocess.run([str(build / "aps5-translator"), str(directory / f"{name}.elf"), str(directory / f"{name}.guest.o")], capture_output=True, text=True, env={**os.environ, "APS5_TRANSLATOR_MODULE": name})
        if translated.returncode != 0:
            return f"translation of {name} failed: {translated.stderr.strip()}"
        objects += ["--module", str(directory / f"{name}.guest.o")]
    (directory / "objects").mkdir()
    shutil.copy2(directory / "guest.o", directory / "objects" / "guest.o")
    linked = subprocess.run([sys.executable, str(HERE.parent / "link_native.py"), "--objects", str(directory / "objects"), "--libs", str(directory / "libs"), "--translator", str(build),
                             "--output", str(directory / "eboot"), *([] if directory.name == "reserved-window" else ["--guest-window", ""]), *objects, "--module", str(table)], capture_output=True, text=True)
    return None if linked.returncode == 0 else f"link failed: {linked.stderr.strip()[-300:]}"


def host_abi(work, name, *selection):
    table = work / f"{name}.c"
    subprocess.run([sys.executable, str(HERE.parent / "host_abi.py"), str(table), *selection], check=True)
    subprocess.run(["clang", "-arch", "arm64", "-c", str(table), "-o", str(work / f"{name}.o")], check=True)
    return work / f"{name}.o"


def abi_library(directory):
    names = ["MixedSum", "QuadSum", "QuadMake", "BigSum", "RectMake", "Twice", "Crowded", "MixedMake", "LongHalf", "TaggedValue", "LongTwice", "VariadicMix", "Wide", "WideMixed", "WideRect", "ExtendedBits", "ExtendedHalf",
             "ExtendedSwap", "ExtendedComplexBits"]
    aliases = [flag for name in names for flag in ("-Wl,-alias,_" + name + ",_" + nid(name),)]
    subprocess.run(["clang", "-arch", "arm64", "-dynamiclib", str(HERE / "abi_library.c"), *aliases, "-install_name", "@rpath/libabi.prx", "-o", str(directory / "libs" / "libabi.prx")], check=True)
    return ["libabi.prx"]


LIBRARY_LOG = re.compile(r"\[\S+:\d+ \w+\] ")
SIGNAL_FIXTURES = ["signal-sets", "underscore-jumps", "signal-context", "signal-handler-mask", "raise-exception", "raise-exception-posix", "raise-in-callback"]
EXPECTED_ERRORS = {
    "unwind-reject-0": "libunwind: getRegister - unsupported x86_64 register", "unwind-reject-1": "libunwind: setRegister - unsupported x86_64 register",
    "unwind-reject-2": "libunwind: getFloatRegister - no x86_64 float registers", "unwind-reject-3": "libunwind: setFloatRegister - no x86_64 float registers"}
EXTRA_LIBRARIES = {**{name: ["libkernel.prx"] for name in ("unwind", "exception-pointer")}, "thread-suspend": ["libkernel.prx", "libkernel_sys.prx"], "libpng": ["libkernel.prx", "libpng16.prx"], "exception-virtuals": ["libkernel.prx", "libSceLibcInternal.prx"],
                   **{name: ["libkernel.prx", "libSceLibcInternal.prx"] for name in ("signals", *(f"signals-reject-{kind}" for kind in range(5)))}, **{name: ["libkernel.prx", "libkernel_sys.prx", "libSceLibcInternal.prx"] for name in ("user-context", "user-context-exit")}, "routine-table": ["libkernel.prx"], "module-unwind": ["libkernel.prx"], "raise-exception-reject": ["libkernel.prx", "libSceLibcInternal.prx"], **{name: ["libkernel.prx", "libSceLibcInternal.prx"] for name in SIGNAL_FIXTURES}, "fiber": ["libkernel.prx", "libSceFiber.prx"], "contexts": ["libkernel.prx", "libkernel_sys.prx", "libSceLibcInternal.prx"],
                   "thread-stack": ["libkernel.prx", "libkernel_sys.prx"], "module-start": ["libkernel.prx"], "reserved-window": ["libkernel.prx"], "module-start-packaged": ["libkernel.prx"], "program-exports-packaged": ["libkernel.prx"], "fenv": ["libkernel.prx"], "mmx": ["libkernel.prx"], **{f"fenv-reject-{which}": ["libkernel.prx"] for which in range(1, 5)}}


def translate_and_run(build, libraries, directory, expected_exit, expected_output, table, host=None, extra=()):
    translated = subprocess.run([str(build / "aps5-translator"), str(directory / "eboot.elf"), str(directory / "guest.o")], capture_output=True, text=True)
    if translated.returncode != 0:
        return f"translation failed: {translated.stderr.strip()}"
    shutil.rmtree(directory / "libs", ignore_errors=True)
    (directory / "libs").mkdir()
    for library in ["libc.prx", *extra]:
        shutil.copy2(libraries / library, directory / "libs" / library)
    built = host(directory) if host else []
    if directory.name in LINKED_MODULES:
        if (error := link_modules(build, directory, table)) is not None:
            return error
    elif directory.name in PACKAGED:
        if (error := package(build, directory, table)) is not None:
            return error
    else:
        subprocess.run(["clang++", "-arch", "arm64", str(directory / "guest.o"), str(table), str(build / "libaps5-translator-runtime.a"),
                        *[str(directory / "libs" / library) for library in ["libc.prx", *extra, *built]],
                        "-Wl,-rpath,@executable_path/libs", "-o", str(directory / "eboot")], check=True)
    executed = subprocess.run([str(directory / "eboot")], capture_output=True, text=True, timeout=60, cwd=directory)
    output = "\n".join(line for line in executed.stdout.splitlines() if not LIBRARY_LOG.match(line)).strip()
    if executed.returncode != expected_exit or output != expected_output:
        return f"exit {executed.returncode}, expected {expected_exit}; output {output!r}: {executed.stderr.strip()[-300:]}"
    if EXPECTED_ERRORS.get(directory.name, "") not in executed.stderr:
        return f"no {EXPECTED_ERRORS[directory.name]!r} in the error output: {executed.stderr.strip()[-300:]}"
    return None


PROVEN_SWITCHES = {
    "jump-table-proven": 1, "jump-table-tail-call": 1, "jump-table-copied-base": 1, "jump-table-late-lea": 1, "jump-table-overread": 1,
    "jump-table-adjacent": 2, "jump-table-interior": 2, "jump-table-masked": 2, "jump-table-distant": 2, "jump-table-shared-base": 2, "jump-table-writable": 0, "jump-table-wide-index": 0, "jump-table-unbounded": 0, "jump-table-merged": 0, "jump-table-spilled": 0}
PROVEN_TARGETS = {"jump-table-adjacent": 4, "jump-table-interior": 4, "jump-table-overread": 2}
NO_UNSUPPORTED = {"jump-table-interior"}


def switch_error(build, directory, name):
    census = subprocess.run([str(build / "aps5-translator"), str(directory / "eboot.elf"), str(directory / "census.o"), "--census"], capture_output=True, text=True, check=True)
    if "jump tables no jump was matched to: 0\n" not in census.stderr:
        return f"jump tables without a jump: {census.stderr.strip()}"
    found = {key: int(value) for key, value in (line.split() for line in census.stdout.splitlines() if line.startswith(("proven_", "unsupported_total ")))}
    if found["proven_switches"] != PROVEN_SWITCHES[name]:
        return f"{found['proven_switches']} proven switches, expected {PROVEN_SWITCHES[name]}"
    if found["proven_targets"] != PROVEN_TARGETS.get(name, found["proven_targets"]):
        return f"{found['proven_targets']} proven targets, expected {PROVEN_TARGETS[name]}"
    if name in NO_UNSUPPORTED and found["unsupported_total"] != 0:
        return f"{found['unsupported_total']} unsupported instructions, expected none"
    return None


def main():
    build, libraries = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    temporary = len(sys.argv) <= 3
    work = pathlib.Path(sys.argv[3]) if not temporary else pathlib.Path(tempfile.mkdtemp(prefix="anyps5-native-"))
    work.mkdir(parents=True, exist_ok=True)
    cases = [("import", lambda d: (d / "eboot.elf").write_bytes(import_fixture()), 0, "hello from a PS5 ELF on macOS")]
    if not guesttools.available():
        raise SystemExit("LLVM with clang++, llvm-nm and llvm-objcopy, and ld.lld on the PATH, are needed to build the fixtures")
    cases.append(("lifter-smoke", compiled("lifter_smoke.c"), 28, "3b0c6e4bf8726a1c"))
    cases.append(("unaligned-pointer", compiled("unaligned_pointer_smoke.c"), 15, ""))
    cases.append(("jump-table-overread", compiled("jump_table_overread_smoke.c"), 40, ""))
    cases.append(("jump-table-late-lea", compiled("jump_table_late_lea_smoke.c"), 40, ""))
    cases.append(("jump-table-shared-base", compiled("jump_table_shared_base_smoke.c"), 40, ""))
    cases.append(("jump-table-distant", compiled("jump_table_distant_smoke.c"), 40, ""))
    cases.append(("jump-table-masked", compiled("jump_table_masked_smoke.c"), 48, ""))
    cases.append(("jump-table-merged", compiled("jump_table_merged_smoke.c"), 15, ""))
    cases.append(("jump-table-spilled", compiled("jump_table_spilled_smoke.c"), 90, ""))
    cases.append(("jump-table-unbounded", compiled("jump_table_unbounded_smoke.c"), 7, ""))
    cases.append(("jump-table-copied-base", compiled("jump_table_copied_base_smoke.c"), 31, ""))
    cases.append(("jump-table-proven", compiled("jump_table_proven_smoke.c"), 47, ""))
    cases.append(("jump-table-adjacent", compiled("jump_table_adjacent_smoke.c"), 31, ""))
    cases.append(("jump-table-interior", compiled("jump_table_interior_smoke.c"), 31, ""))
    cases.append(("jump-table-tail-call", compiled("jump_table_tail_call_smoke.c"), 15, ""))
    cases.append(("jump-table-writable", compiled("jump_table_writable_smoke.c"), 7, ""))
    cases.append(("jump-table-wide-index", compiled("jump_table_wide_index_smoke.c"), 7, ""))
    cases.append(("hidden-result", compiled("hidden_result_smoke.c"), 0, ""))
    cases.append(("host-abi", compiled("abi_smoke.c"), 0, "", abi_library))
    cases.append(("setjmp", compiled("setjmp_smoke.c"), 0, ""))
    cases.append(("fiber", compiled("fiber_smoke.c"), 0, ""))
    cases.append(("thread-stack", compiled("thread_stack_smoke.c"), 0, ""))
    cases.append(("module-start", module_start, 0, ""))
    cases.append(("module-start-packaged", module_start, 0, ""))
    cases.append(("program-exports-packaged", program_exports, 0, ""))
    cases.extend((name, compiled(f"{name.replace('-', '_')}_smoke.cpp"), 0, "") for name in SIGNAL_FIXTURES)
    cases.append(("raise-exception-reject", compiled("raise_exception_posix_smoke.cpp", ["-DREJECT"]), -6, ""))
    cases.append(("unwind", compiled("unwind_smoke.cpp"), 0, ""))
    cases.extend((f"unwind-reject-{which}", compiled("unwind_smoke.cpp", [f"-DREJECT={which}"]), -6, "") for which in range(4))
    cases.append(("exception-pointer", compiled("exception_pointer_smoke.cpp"), 0, ""))
    cases.append(("exception-virtuals", compiled_with_heap("exception_virtuals_smoke.cpp"), 0, ""))
    cases.append(("thread-suspend", compiled("thread_suspend_smoke.cpp"), 0, ""))
    cases.append(("libpng", compiled_with_heap("libpng_smoke.cpp"), 0, ""))
    cases.append(("module-unwind", module_unwind, 0, ""))
    cases.append(("reserved-window", compiled("reserved_window_smoke.c"), 0, ""))
    cases.append(("routine-table", compiled("routine_table_smoke.cpp"), 0, ""))
    cases.append(("signals", compiled("signals_smoke.cpp"), 0, ""))
    cases += [(f"signals-reject-{kind}", compiled("signals_smoke.cpp", [f"-DREJECT={kind}"]), 7 if kind == 3 else -6, "") for kind in range(5)]
    cases.append(("user-context", compiled("user_context_smoke.cpp", ["-fno-omit-frame-pointer"]), 0, ""))
    cases.append(("user-context-exit", compiled("user_context_smoke.cpp", ["-fno-omit-frame-pointer", "-DEXIT_ON_RETURN"]), 0, ""))
    cases.append(("contexts", compiled("context_smoke.c"), 0, ""))
    cases.append(("fenv", compiled("fenv_smoke.c"), 0, ""))
    cases.append(("mmx", compiled("mmx_smoke.c", ["-mssse3"]), 0, ""))
    cases.extend((f"fenv-reject-{which}", compiled("fenv_smoke.c", [f"-DREJECT={which}"]), -6, "") for which in range(1, 5))
    cases.append(("vector-smoke", compiled("vector_smoke.c", VECTOR_FLAGS), 20, "487f29a16d809914"))
    cases.append(("x87-string-smoke", compiled("x87_string_smoke.c", VECTOR_FLAGS + ["-msse4.2"]), 92, "5ba177f3f05e5d5c"))
    tables = {None: host_abi(work, "host_abi_libc", "--build", str(libraries.resolve().parents[2]), "--libraries", "libc", "libSceLibcInternal", "libpng16"),
              abi_library: host_abi(work, "host_abi_fixture", "--sources", str(HERE / "abi_library.c"))}
    checked = subprocess.run([str(build / "state-addresses-test")], capture_output=True, text=True)
    failures = int(checked.returncode != 0)
    print("FAIL state-addresses: " + checked.stderr.strip() if failures else "PASS state-addresses")
    checked = subprocess.run([sys.executable, str(HERE.parents[1] / "tests/test_host_abi.py")], capture_output=True, text=True)
    complete = checked.returncode == 0 and "skipped=" not in checked.stderr
    print("PASS calling-tables" if complete else "FAIL calling-tables: " + checked.stderr.strip())
    failures += not complete
    for name, build_fixture, expected_exit, expected_output, *host in cases:
        host = host[0] if host else None
        directory = work / name
        shutil.rmtree(directory, ignore_errors=True)
        directory.mkdir(parents=True)
        build_fixture(directory)
        error = translate_and_run(build, libraries, directory, expected_exit, expected_output, tables[host], host, EXTRA_LIBRARIES.get(name, ()))
        if error is None and name in PROVEN_SWITCHES:
            error = switch_error(build, directory, name)
        print(f"{'PASS' if error is None else 'FAIL'} {name}" + ("" if error is None else f": {error}"))
        failures += error is not None
    print(f"Native fixtures: {len(cases) + 2 - failures}/{len(cases) + 2}")
    if failures:
        raise SystemExit(f"{failures} native fixture(s) failed; their files are in {work}")
    if temporary:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
