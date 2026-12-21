"""Translates the macOS relinker fixtures to arm64 and runs them against arm64 engine libraries.

usage: run_engine_fixtures.py <build-translator> <arm64 patched prx directory> <fixtures directory> [work directory]

<fixtures directory> is core/relinker/relinker/tests/macos of the engine tree the libraries were built
from; each case keeps that runner's expected exit status."""
import os, pathlib, shutil, signal, subprocess, sys, tempfile


def main():
    build, libraries, fixtures = (pathlib.Path(argument).resolve() for argument in sys.argv[1:4])
    work = pathlib.Path(sys.argv[4]) if len(sys.argv) > 4 else pathlib.Path(tempfile.mkdtemp(prefix="anyps5-engine-fixtures-"))
    sys.path.insert(0, str(fixtures))
    sys.path.insert(0, str(fixtures.parent))
    import guesttools
    import run_macos_fixtures as runner
    from import_fixture import fixture as import_fixture
    from tls_fixture import fixture as tls_fixture
    cases = [
        ("import", lambda d: (d / "eboot.elf").write_bytes(import_fixture()), 0),
        ("tls", lambda d: (d / "eboot.elf").write_bytes(tls_fixture()), 136),
    ]
    if guesttools.available():
        cases += [("exception", runner.compiled_exception, 43), ("c-cleanup", runner.compiled_c_cleanup, 47), ("threads", runner.compiled_threads, 51)]

        def message_passing(directory):
            guesttools.stub_library(["exit"], str(directory / "libc.prx"), "libc.prx")
            guesttools.stub_library(["scePthreadCreate", "scePthreadJoin"], str(directory / "libkernel.prx"), "libkernel.prx")
            guesttools.compile(str(pathlib.Path(__file__).resolve().parent / "message_passing_smoke.c"), str(directory / "main.o"), extra=["-x", "c"])
            guesttools.nidify(str(directory / "main.o"), str(directory / "main.nid.o"))
            guesttools.link_executable([str(directory / "main.nid.o")], [str(directory / "libc.prx"), str(directory / "libkernel.prx")], str(directory / "eboot.elf"))
        cases.append(("message-passing", message_passing, 0))

        def compiled_cpp(source):
            def build_fixture(directory):
                guesttools.compile(str(pathlib.Path(__file__).resolve().parent / source), str(directory / "main.o"))
                names = guesttools.symbols(str(directory / "main.o"), "-u")
                guesttools.nidify(str(directory / "main.o"), str(directory / "main.nid.o"))
                guesttools.stub_library(names, str(directory / "libc.prx"), "libc.prx")
                guesttools.link_executable([str(directory / "main.nid.o")], [str(directory / "libc.prx")], str(directory / "eboot.elf"))
            return build_fixture
        cases.append(("callback-exception", compiled_cpp("callback_exception_smoke.cpp"), 65))
        cases.append(("landing-pad-sites", compiled_cpp("landing_pad_sites_smoke.cpp"), 63))
    selected = os.environ.get("APS5_ENGINE_FIXTURES")
    if selected:
        cases = [case for case in cases if case[0] in selected.split(",")]
    failures = 0
    for name, build_fixture, expected in cases:
        directory = work / name
        shutil.rmtree(directory, ignore_errors=True)
        directory.mkdir(parents=True)
        build_fixture(directory)
        translated = subprocess.run([str(build / "aps5-translator"), str(directory / "eboot.elf"), str(directory / "guest.o")], capture_output=True, text=True)
        if translated.returncode != 0:
            print(f"FAIL {name}: translation: {translated.stderr.strip()[-300:]}")
            failures += 1
            continue
        (directory / "libs").symlink_to(libraries)
        linked = subprocess.run(["clang++", "-arch", "arm64", str(directory / "guest.o"), str(build / "libaps5-translator-runtime.a"), str(libraries / "libc.prx"), str(libraries / "libkernel.prx"),
                                 "-Wl,-rpath,@executable_path/libs", "-o", str(directory / "eboot")], capture_output=True, text=True)
        if linked.returncode != 0:
            print(f"FAIL {name}: link: {linked.stderr.strip()[-400:]}")
            failures += 1
            continue
        try:
            executed = subprocess.run([str(directory / "eboot")], capture_output=True, text=True, timeout=60, cwd=directory)
            code, detail = executed.returncode, executed.stderr.strip()[-400:]
        except subprocess.TimeoutExpired:
            code, detail = "timeout", ""
        ok = code == expected
        print(f"{'PASS' if ok else 'FAIL'} {name}" + ("" if ok else f": exit {code}, expected {expected}: {detail}"))
        failures += not ok
    if failures:
        raise SystemExit(f"{failures} engine fixture(s) failed; their files are in {work}")


if __name__ == "__main__":
    main()
