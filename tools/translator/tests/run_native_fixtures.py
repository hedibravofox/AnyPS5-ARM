"""Translates the macOS fixtures to native arm64 and runs them without Rosetta.

usage: run_native_fixtures.py <build-translator> <arm64 libs directory> [work directory]"""
import os, pathlib, re, shutil, subprocess, sys, tempfile

HERE = pathlib.Path(__file__).resolve().parent
FIXTURES = HERE.parents[2] / "core/relinker/relinker/tests/macos"
sys.path.insert(0, str(FIXTURES))

import guesttools
from nid import nid
from import_fixture import fixture as import_fixture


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


LINKED_MODULES = {"module-start": MODULE_START, "module-unwind": MODULE_UNWIND}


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
                             "--output", str(directory / "eboot"), "--guest-window", "", *objects, "--module", str(table)], capture_output=True, text=True)
    return None if linked.returncode == 0 else f"link failed: {linked.stderr.strip()[-300:]}"


def host_reference(source, flags, work):
    """Builds the source for x86-64 macOS and runs it under Rosetta: (exit code, output), or None.

    The reference is built without optimization: Rosetta (macOS 26) miscomputes some optimized AVX
    sequences, such as a vcvtss2sd of a reloaded register right after vcmpunordss and vextractps."""
    binary = work / (pathlib.Path(source).stem + "-host")
    built = subprocess.run([f"{guesttools.LLVM}/clang", "-arch", "x86_64", "-O0", *flags, "-DMAIN_WRAPPER", str(HERE / source), "-o", str(binary)], capture_output=True, text=True)
    if built.returncode != 0:
        print(f"SKIP {source}: host build failed: {built.stderr.strip()[-300:]}")
        return None
    executed = subprocess.run(["arch", "-x86_64", str(binary)], capture_output=True, text=True, timeout=60)
    return executed.returncode, executed.stdout.strip()


def host_abi(work, name, *selection):
    table = work / f"{name}.c"
    subprocess.run([sys.executable, str(HERE.parent / "host_abi.py"), str(table), *selection], check=True)
    subprocess.run(["clang", "-arch", "arm64", "-c", str(table), "-o", str(work / f"{name}.o")], check=True)
    return work / f"{name}.o"


def abi_library(directory):
    names = ["MixedSum", "QuadSum", "QuadMake", "BigSum", "RectMake", "Twice", "Crowded", "MixedMake", "LongHalf", "TaggedValue", "LongTwice", "VariadicMix", "ExtendedBits", "ExtendedHalf",
             "ExtendedSwap", "ExtendedComplexBits"]
    aliases = [flag for name in names for flag in ("-Wl,-alias,_" + name + ",_" + nid(name),)]
    subprocess.run(["clang", "-arch", "arm64", "-dynamiclib", str(HERE / "abi_library.c"), *aliases, "-install_name", "@rpath/libabi.prx", "-o", str(directory / "libs" / "libabi.prx")], check=True)
    return ["libabi.prx"]


LIBRARY_LOG = re.compile(r"\[\S+:\d+ \w+\] ")
SIGNAL_FIXTURES = ["signal-sets", "underscore-jumps", "signal-context", "signal-handler-mask", "raise-exception", "raise-exception-posix", "raise-in-callback"]
EXTRA_LIBRARIES = {**{name: ["libkernel.prx", "libSceLibcInternal.prx"] for name in ("signals", *(f"signals-reject-{kind}" for kind in range(3)))}, **{name: ["libkernel.prx", "libkernel_sys.prx", "libSceLibcInternal.prx"] for name in ("user-context", "user-context-exit")}, "routine-table": ["libkernel.prx"], "module-unwind": ["libkernel.prx"], "raise-exception-reject": ["libkernel.prx", "libSceLibcInternal.prx"], **{name: ["libkernel.prx", "libSceLibcInternal.prx"] for name in SIGNAL_FIXTURES}, "fiber": ["libkernel.prx", "libSceFiber.prx"], "contexts": ["libkernel.prx", "libkernel_sys.prx", "libSceLibcInternal.prx"],
                   "thread-stack": ["libkernel.prx", "libkernel_sys.prx"], "module-start": ["libkernel.prx"], "fenv": ["libkernel.prx"], "mmx": ["libkernel.prx"], **{f"fenv-reject-{which}": ["libkernel.prx"] for which in range(1, 5)}}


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
    else:
        subprocess.run(["clang++", "-arch", "arm64", str(directory / "guest.o"), str(table), str(build / "libaps5-translator-runtime.a"),
                        *[str(directory / "libs" / library) for library in ["libc.prx", *extra, *built]],
                        "-Wl,-rpath,@executable_path/libs", "-o", str(directory / "eboot")], check=True)
    executed = subprocess.run([str(directory / "eboot")], capture_output=True, text=True, timeout=60, cwd=directory)
    output = "\n".join(line for line in executed.stdout.splitlines() if not LIBRARY_LOG.match(line)).strip()
    if executed.returncode != expected_exit or output != expected_output:
        return f"exit {executed.returncode}, expected {expected_exit}; output {output!r}: {executed.stderr.strip()[-300:]}"
    return None


PROVEN_SWITCHES = {
    "jump-table-proven": 1, "jump-table-tail-call": 1, "jump-table-copied-base": 1, "jump-table-late-lea": 1, "jump-table-overread": 1,
    "jump-table-adjacent": 2, "jump-table-interior": 2, "jump-table-masked": 2, "jump-table-distant": 2, "jump-table-shared-base": 2, "jump-table-writable": 0, "jump-table-wide-index": 0, "jump-table-unbounded": 0, "jump-table-merged": 0}
PROVEN_TARGETS = {"jump-table-adjacent": 4, "jump-table-interior": 4, "jump-table-overread": 2}
NO_UNSUPPORTED = {"jump-table-interior"}


def switch_error(build, directory, name):
    census = subprocess.run([str(build / "aps5-translator"), str(directory / "eboot.elf"), str(directory / "census.o"), "--census"], capture_output=True, text=True, check=True).stdout
    found = {key: int(value) for key, value in (line.split() for line in census.splitlines() if line.startswith(("proven_", "unsupported_total ")))}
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
    cases = [("import", lambda d: (d / "eboot.elf").write_bytes(import_fixture()), 0, "hello from a PS5 ELF on macOS")]
    if guesttools.available():
        cases.append(("lifter-smoke", compiled("lifter_smoke.c"), 28, "3b0c6e4bf8726a1c"))
        cases.append(("unaligned-pointer", compiled("unaligned_pointer_smoke.c"), 15, ""))
        cases.append(("jump-table-overread", compiled("jump_table_overread_smoke.c"), 40, ""))
        cases.append(("jump-table-late-lea", compiled("jump_table_late_lea_smoke.c"), 40, ""))
        cases.append(("jump-table-shared-base", compiled("jump_table_shared_base_smoke.c"), 40, ""))
        cases.append(("jump-table-distant", compiled("jump_table_distant_smoke.c"), 40, ""))
        cases.append(("jump-table-masked", compiled("jump_table_masked_smoke.c"), 48, ""))
        cases.append(("jump-table-merged", compiled("jump_table_merged_smoke.c"), 15, ""))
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
        cases.extend((name, compiled(f"{name.replace('-', '_')}_smoke.cpp"), 0, "") for name in SIGNAL_FIXTURES)
        cases.append(("raise-exception-reject", compiled("raise_exception_posix_smoke.cpp", ["-DREJECT"]), -6, ""))
        cases.append(("module-unwind", module_unwind, 0, ""))
        cases.append(("routine-table", compiled("routine_table_smoke.cpp"), 0, ""))
        cases.append(("signals", compiled("signals_smoke.cpp"), 0, ""))
        cases += [(f"signals-reject-{kind}", compiled("signals_smoke.cpp", [f"-DREJECT={kind}"]), -6, "") for kind in range(3)]
        cases.append(("user-context", compiled("user_context_smoke.cpp", ["-fno-omit-frame-pointer"]), 0, ""))
        cases.append(("user-context-exit", compiled("user_context_smoke.cpp", ["-fno-omit-frame-pointer", "-DEXIT_ON_RETURN"]), 0, ""))
        cases.append(("contexts", compiled("context_smoke.c"), 0, ""))
        cases.append(("fenv", compiled("fenv_smoke.c"), 0, ""))
        cases.append(("mmx", compiled("mmx_smoke.c", ["-mssse3"]), 0, ""))
        cases.extend((f"fenv-reject-{which}", compiled("fenv_smoke.c", [f"-DREJECT={which}"]), -6, "") for which in range(1, 5))
        expected = host_reference("vector_smoke.c", VECTOR_FLAGS, work)
        if expected is not None:
            cases.append(("vector-smoke", compiled("vector_smoke.c", VECTOR_FLAGS), *expected))
        expected = host_reference("x87_string_smoke.c", VECTOR_FLAGS + ["-msse4.2"], work)
        if expected is not None:
            cases.append(("x87-string-smoke", compiled("x87_string_smoke.c", VECTOR_FLAGS + ["-msse4.2"]), *expected))
    tables = {None: host_abi(work, "host_abi_libc", "--build", str(libraries.resolve().parents[2]), "--libraries", "libc", "libSceLibcInternal"),
              abi_library: host_abi(work, "host_abi_fixture", "--sources", str(HERE / "abi_library.c"))}
    checked = subprocess.run([str(build / "state-addresses-test")], capture_output=True, text=True)
    failures = int(checked.returncode != 0)
    print("FAIL state-addresses: " + checked.stderr.strip() if failures else "PASS state-addresses")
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
    if failures:
        raise SystemExit(f"{failures} native fixture(s) failed; their files are in {work}")
    if temporary:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
