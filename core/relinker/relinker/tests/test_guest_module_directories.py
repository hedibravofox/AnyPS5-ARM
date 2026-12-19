from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from guest_import_fixtures import dynamic
from test_guest_intel_trampolines import PLAIN_SITE, elf_loads, guest_fixture, main_fixture


def module_with_symbol(exported, symbolic=False):
    image = guest_fixture(PLAIN_SITE, symbolic=symbolic)
    name = b"\0shared#A#B\0"
    image[0x800:0x800 + len(name)] = name
    struct.pack_into("<Q", image, 0x618, len(name))
    struct.pack_into("<Q", image, 0x628, 0x2280)
    struct.pack_into("<IIIII", image, 0x840, 1, 2, 1, 0, 0)
    struct.pack_into("<IBBHQQ", image, 0x898, 1, 0x12, 0,
                     1 if exported else 0, 0x1000 if exported else 0, 1 if exported else 0)
    if not exported:
        struct.pack_into("<Q", image, 0x668, 24)
        struct.pack_into("<QQq", image, 0x900, 0x2320, (1 << 32) | 6, 0)
    return image


def module_with_soname(soname, duplicate_alias=False):
    image = module_with_symbol(True)
    alias = b"shared#C#B\0" if duplicate_alias else b""
    strings = b"\0shared#A#B\0" + alias + soname.encode() + b"\0"
    image[0x800:0x800 + len(strings)] = strings
    if duplicate_alias:
        struct.pack_into("<II", image, 0x840, 1, 3)
        struct.pack_into("<IBBHQQ", image, 0x8B0, 12, 0x12, 0, 1, 0x1000, 1)
    dynamic(image, 0x600, 176, [(5, 0x2200), (10, len(strings)), (6, 0x2280), (11, 24),
                                (4, 0x2240), (7, 0x2300), (8, 0), (9, 24), (14, 12 + len(alias))])
    return image


def provider(value, soname=None, code=None, main_stack_entry=False):
    image = module_with_symbol(True)
    code = code or b'\xb8' + struct.pack('<I', value) + b'\xc3'
    image[0x400:0x400 + len(code)] = code
    struct.pack_into('<Q', image, 0x898 + 16, len(code))
    if soname:
        strings = b'\0shared#A#B\0' + soname.encode() + b'\0'
        image[0x800:0x800 + len(strings)] = strings
        tags = [(5, 0x2200), (10, len(strings)), (6, 0x2280), (11, 24),
                (4, 0x2240), (7, 0x2300), (8, 0), (9, 24), (14, 12)]
        dynamic(image, 0x600, 176, tags)
    if main_stack_entry:
        assert soname is None
        strings = b'\0shared#A#B\0EnterGuestMainStack_nid_no_patch\0'
        image[0x800:0x800 + len(strings)] = strings
        struct.pack_into('<Q', image, 0x618, len(strings))
        struct.pack_into('<IIIIII', image, 0x840, 1, 3, 1, 0, 2, 0)
        struct.pack_into('<IBBHQQ', image, 0x8b0, 12, 0x12, 0, 1, 0x1040, 2)
        image[0x440:0x442] = b'\xff\xe6'
    return image


def consumer(owner, symbol='shared#A#B', expected=22, module_name=None, needed_module_tag=0x61000045):
    image = module_with_symbol(False)
    strings = b'\0' + symbol.encode() + b'\0' + owner.encode() + b'\0'
    owner_offset = len(symbol) + 2
    module_offset = owner_offset
    if module_name is not None:
        module_offset = len(strings)
        strings += module_name.encode() + b'\0'
    image[0x800:0x800 + len(strings)] = strings
    tags = [(5, 0x2200), (10, len(strings)), (6, 0x2280), (11, 24),
            (4, 0x2240), (7, 0x2300), (8, 24), (9, 24), (12, 0x1010),
            (1, owner_offset), (needed_module_tag, (1 << 48) | module_offset)]
    dynamic(image, 0x600, 176, tags)
    code = b'\xff\x15' + struct.pack('<i', 0x2320 - 0x1016) + bytes([0x83, 0xf8, expected, 0x74, 2, 0x0f, 0x0b, 0xc3])
    image[0x410:0x410 + len(code)] = code
    return image


def needed_libraries(image):
    loads = elf_loads(image)

    def offset(address):
        for header in loads:
            if header[3] <= address < header[3] + header[5]:
                return header[2] + address - header[3]
        raise AssertionError(f"Unmapped address: {address:#x}")

    phoff, = struct.unpack_from("<Q", image, 32)
    phsize, phcount = struct.unpack_from("<HH", image, 54)
    dynamic = next(struct.unpack_from("<IIQQQQQQ", image, phoff + index * phsize)
                   for index in range(phcount)
                   if struct.unpack_from("<I", image, phoff + index * phsize)[0] == 2)
    tags = []
    for position in range(dynamic[2], dynamic[2] + dynamic[5], 16):
        tag, value = struct.unpack_from("<qQ", image, position)
        if tag == 0:
            break
        tags.append((tag, value))
    strings = offset(next(value for tag, value in tags if tag == 5))
    return [image[strings + value:image.index(0, strings + value)].decode()
            for tag, value in tags if tag == 1]


def dynamic_flags(image):
    phoff, = struct.unpack_from("<Q", image, 32)
    phsize, phcount = struct.unpack_from("<HH", image, 54)
    dynamic = next(struct.unpack_from("<IIQQQQQQ", image, phoff + index * phsize)
                   for index in range(phcount)
                   if struct.unpack_from("<I", image, phoff + index * phsize)[0] == 2)
    for position in range(dynamic[2], dynamic[2] + dynamic[5], 16):
        tag, value = struct.unpack_from("<qQ", image, position)
        if tag == 0:
            break
        if tag == 30:
            return value
    return 0


def main():
    relinker = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="anyps5-module-directories-") as directory:
        work = Path(directory)

        def convert(case, options=()):
            source = case / "input.elf"
            source.write_bytes(main_fixture())
            output = case / "output.elf"
            result = subprocess.run([str(relinker), *options, str(source), str(output)],
                                    capture_output=True, text=True, timeout=30)
            return result, output

        for standard in (None, "sce_module", "sce_modules"):
            case = work / f"{standard}"
            prx = case / "prx"
            prx.mkdir(parents=True)
            provider = (case / standard) if standard else prx
            provider.mkdir(exist_ok=True)
            (provider / "provider.prx").write_bytes(module_with_symbol(True, symbolic=True))
            (prx / "consumer.prx").write_bytes(module_with_symbol(False))
            (prx / "ignored.txt").write_text("not ELF")
            (prx / "old.prx.guest.prx").write_bytes(guest_fixture(PLAIN_SITE))
            result, output = convert(case)
            assert result.returncode == 0, (result.stdout, result.stderr)
            artifacts = list((case / "app0").rglob("*.guest.prx"))
            expected = {case / "app0" / (standard or "prx") / "provider.prx.guest.prx",
                        case / "app0" / "prx" / "consumer.prx.guest.prx"}
            assert set(artifacts) == expected, artifacts
            for artifact in artifacts:
                assert artifact.read_bytes().startswith(b"\x7fELF")
                tree = result.stdout.split("Arrange the files like this:\n", 1)[1]
                assert f"-- {artifact.parent.name}/\n" in tree, tree
                assert f"              |-- {artifact.name}\n" in tree, tree
            symbolic_module = case / "app0" / (standard or "prx") / "provider.prx.guest.prx"
            assert dynamic_flags(symbolic_module.read_bytes()) == 10
            needed = needed_libraries(output.read_bytes())
            assert needed == [f"$ORIGIN/app0/{standard or 'prx'}/provider.prx.guest.prx",
                              "$ORIGIN/app0/prx/consumer.prx.guest.prx"], needed
            consumer = case / "app0" / "prx" / "consumer.prx.guest.prx"
            assert dynamic_flags(consumer.read_bytes()) == 8
            needed = needed_libraries(consumer.read_bytes())
            assert needed == [f"$ORIGIN/{'../' + standard + '/' if standard else ''}provider.prx.guest.prx"], needed

        case = work / f"exclude"
        for name in ("sce_module", "prx"):
            (case / name).mkdir(parents=True)
            (case / name / "omit.prx").write_bytes(module_with_symbol(True))
        result, output = convert(case, ["--exclude-sce-module", "omit.prx"])
        assert result.returncode == 0 and output.exists(), result.stderr
        assert not (case / "app0").exists(), case
        result, _ = convert(case, ["--exclude-sce-module", "missing.prx"])
        assert result.returncode == 2 and "file not found" in result.stderr, result.stderr
        (case / "prx" / "missing.prx").mkdir()
        result, _ = convert(case, ["--exclude-sce-module", "omit.prx", "--exclude-sce-module", "missing.prx"])
        assert result.returncode == 2 and "Excluded guest module file not found: missing.prx" in result.stderr, (
            result.returncode, result.stderr)

        case = work / f"invalid"
        case.mkdir()
        (case / "prx").write_text("not a directory")
        result, output = convert(case)
        assert result.returncode == 2 and "not a directory" in result.stderr, result.stderr
        assert not output.exists(), output

        for magic in (b"\x4f\x15\x3d\x1d", b"\x54\x14\xf5\xee"):
            case = work / f"self-{magic.hex()}"
            for name in ("sce_module", "prx"):
                (case / name).mkdir(parents=True)
            (case / "sce_module" / "libc.prx").write_bytes(magic + bytes(0x1000))
            (case / "prx" / "provider.prx").write_bytes(module_with_symbol(True))
            result, output = convert(case)
            assert result.returncode == 0 and output.exists(), result.stderr
            warning = "Skipping SELF container: sce_module/libc.prx (unwrap it before relinking)"
            assert result.stdout.count(warning) == 1, result.stdout
            assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"provider.prx.guest.prx"}
            result, output = convert(case, ["--exclude-sce-module", "libc.prx"])
            assert result.returncode == 0 and output.exists(), result.stderr
            assert warning not in result.stdout, result.stdout
            assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"provider.prx.guest.prx"}

        case = work / f"backup-copies"
        (case / "sce_module").mkdir(parents=True)
        for name in ("libSceFace.prx", "libSceFace.prx.esbak", "libSceFace.prxbak"):
            (case / "sce_module" / name).write_bytes(module_with_soname("libSceFace.prx"))
        result, output = convert(case)
        assert result.returncode == 0 and output.exists(), (result.stdout, result.stderr)
        for name in ("libSceFace.prx.esbak", "libSceFace.prxbak"):
            skipped = f"Skipping backup copy: sce_module/{name} (same SONAME as sce_module/libSceFace.prx)"
            assert result.stdout.count(skipped) == 1, result.stdout
        assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"libSceFace.prx.guest.prx"}

        case = work / f"backup-alias"
        (case / "sce_module").mkdir(parents=True)
        for name in ("libSceFace.prx", "libSceFace.prx.esbak"):
            (case / "sce_module" / name).write_bytes(module_with_soname("libSceFace.prx", True))
        result, output = convert(case)
        skipped = "Skipping backup copy: sce_module/libSceFace.prx.esbak (same SONAME as sce_module/libSceFace.prx)"
        assert result.stdout.count(skipped) == 1, result.stdout
        assert result.returncode == 0 and output.exists(), (result.stdout, result.stderr)
        assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"libSceFace.prx.guest.prx"}

        case = work / f"prefixed-libraries"
        (case / "sce_module").mkdir(parents=True)
        for name in ("libfoo.so.1", "libfoo.so.10"):
            (case / "sce_module" / name).write_bytes(module_with_soname(name))
        result, output = convert(case)
        assert result.returncode == 0 and output.exists(), (result.stdout, result.stderr)
        assert "Skipping backup copy" not in result.stdout, result.stdout
        assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"libfoo.so.1.guest.prx", "libfoo.so.10.guest.prx"}

        case = work / f"backup-of-self"
        (case / "sce_module").mkdir(parents=True)
        (case / "sce_module" / "libSceFace.prx").write_bytes(b"\x4f\x15\x3d\x1d" + bytes(0x1000))
        (case / "sce_module" / "libSceFace.prx.esbak").write_bytes(module_with_soname("libSceFace.prx"))
        result, output = convert(case)
        assert result.returncode == 0 and output.exists(), (result.stdout, result.stderr)
        assert "Skipping backup copy" not in result.stdout, result.stdout
        assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"libSceFace.prx.esbak.guest.prx"}

        case = work / f"ambiguous"
        for name in ("sce_module", "sce_modules", "prx"):
            (case / name).mkdir(parents=True)
        result, output = convert(case)
        assert result.returncode == 2 and "Both sce_module and sce_modules" in result.stderr, result.stderr
        assert not output.exists(), output

        case = work / f"duplicate"
        for name in ("sce_module", "prx"):
            (case / name).mkdir(parents=True)
            (case / name / f"{name}.prx").write_bytes(module_with_symbol(True))
        result, output = convert(case)
        assert result.returncode == 0 and output.exists(), result.stderr
        assert {path.name for path in (case / "app0").rglob("*.guest.prx")} == {"sce_module.prx.guest.prx", "prx.prx.guest.prx"}

        case = work / f"ambiguous-import"
        for name in ("sce_module", "prx"):
            (case / name).mkdir(parents=True)
            (case / name / f"{name}.prx").write_bytes(module_with_symbol(True))
        (case / "prx" / "consumer.prx").write_bytes(module_with_symbol(False))
        result, output = convert(case)
        assert result.returncode == 2 and "Ambiguous guest import" in result.stderr and "shared" in result.stderr, result.stderr
        assert not output.exists() and not (case / "app0").exists(), output

    print("Guest module directory integration tests passed")


if __name__ == "__main__":
    main()
