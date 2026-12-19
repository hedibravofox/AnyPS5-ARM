import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_guest_intel_trampolines import PLAIN_SITE, guest_fixture, main_fixture
from test_linux_desktop_entry_output import png
from test_secondary_output_collisions import prepare_secondary


def check_executable_hardlinks(relinker, work):
    previous = b"previous output"
    for output_name in ("executable", "secondary-one"):
        for input_name in ("input.elf", "sample.prx", "secondary-one.bin"):
            case = work / f"hardlink-{output_name}-{input_name}"
            command, outputs, inputs = prepare_secondary(case)
            protected = next(path for path in inputs if path.name == input_name)
            target = outputs[output_name]
            os.link(protected, target)
            for path in outputs.values():
                if path != target:
                    path.write_bytes(previous)
            mode = protected.stat().st_mode
            links = protected.stat().st_nlink
            result = subprocess.run([str(relinker), *command], cwd=case,
                                    capture_output=True, text=True, encoding="utf-8", timeout=20)
            assert result.returncode == 2 and "output would overwrite" in result.stderr, (
                output_name, input_name, result.stdout, result.stderr)
            for path, original in inputs.items():
                assert path.read_bytes() == original, path
            for path in outputs.values():
                assert path.read_bytes() == (inputs[protected] if path == target else previous), path
            assert protected.stat().st_mode == mode
            assert protected.stat().st_nlink == links
            assert os.path.samefile(protected, target)
            assert not list(case.rglob(".anyps5-output-identity-*"))

    case = work / "distinct-input-hardlinks"
    command, outputs, inputs = prepare_secondary(case)
    links = case / "separate-links"
    links.mkdir()
    for index, path in enumerate(inputs):
        os.link(path, links / f"input-{index}")
    original = next(iter(inputs.values()))
    for name, path in outputs.items():
        path.write_bytes(original)
        os.link(path, links / name)
    result = subprocess.run([str(relinker), *command], cwd=case,
                            capture_output=True, text=True, encoding="utf-8", timeout=20)
    assert result.returncode == 0, (result.stdout, result.stderr)
    for name in ("executable", "secondary-one", "secondary-two"):
        assert outputs[name].read_bytes().startswith(b"\x7fELF")
    for path, original in inputs.items():
        assert path.read_bytes() == original and path.stat().st_nlink == 2, path
    assert not list(case.rglob(".anyps5-output-identity-*"))


def check_registry_inputs(relinker, work, needed=False):
    for module_registry in (False, True):
        for bundled in (False, True):
            for alias in ("direct", "hardlink", "symlink"):
                if bundled and alias == "direct":
                    continue
                case = work / f"registry-{module_registry}-{bundled}-{alias}-{needed}"
                modules = case / "sce_module"
                modules.mkdir(parents=True)
                module = modules / "sample.prx"
                module_original = bytes(guest_fixture(PLAIN_SITE))
                module.write_bytes(module_original)
                output = case / "output.elf"
                suffix = ".needed.json" if needed else ".registry.json"
                registries = [case / ("output" + suffix), case / ("output.sample.prx.guest.prx" + suffix)]
                registry = registries[int(module_registry)]
                source = registry if alias == "direct" else case / "input.elf"
                original = bytes(main_fixture())
                source.write_bytes(original)
                protected = module if bundled else source
                if alias == "hardlink":
                    os.link(protected, registry)
                elif alias == "symlink":
                    registry.symlink_to(protected)
                previous_registry = b"previous registry"
                untouched = registries[int(not module_registry)]
                untouched.write_bytes(previous_registry)
                previous_output = b"previous executable"
                output.write_bytes(previous_output)
                result = subprocess.run([str(relinker), "--registry", str(source), str(output)],
                                        capture_output=True, text=True, encoding="utf-8", timeout=20)
                kind = "Needed libraries" if needed else "Registry"
                expected = f"{kind} output would overwrite an input module" if bundled else f"{kind} output would overwrite the input executable"
                assert result.returncode == 2 and expected in result.stderr, (result.returncode, result.stdout, result.stderr)
                assert source.read_bytes() == original and module.read_bytes() == module_original
                assert output.read_bytes() == previous_output and untouched.read_bytes() == previous_registry
                assert registry.read_bytes() == (module_original if bundled else original)
                assert not (case / "app0").exists()


def check_output_directory(relinker, work):
    for existing in (False, True):
        case = work / f"output-directory-{existing}"
        (case / "sce_module").mkdir(parents=True)
        (case / "sce_module" / "sample.prx").write_bytes(guest_fixture(PLAIN_SITE))
        source = case / "input.elf"
        source.write_bytes(main_fixture())
        target = case / "output"
        if existing:
            target.mkdir()
        output = str(target) if existing else str(target) + os.sep
        result = subprocess.run([str(relinker), str(source), output], cwd=case,
                                capture_output=True, text=True, encoding="utf-8", timeout=20)
        assert result.returncode == 2 and "Executable output is a directory" in result.stderr, (result.stdout, result.stderr)
        assert not (case / "app0").exists() and not (target / "app0").exists()
        assert target.exists() == existing


def check_desktop_inputs(relinker, work):
    for desktop in (False, True):
        for bundled in (False, True):
            for alias in ("direct", "hardlink", "symlink"):
                for registry in (False, True):
                    case = work / f"desktop-{desktop}-{bundled}-{alias}-{registry}"
                    modules = case / "sce_module"
                    modules.mkdir(parents=True)
                    sce_sys = case / "sce_sys"
                    sce_sys.mkdir()
                    image = png(1, 1)
                    (sce_sys / "icon0.png").write_bytes(image)
                    output = (modules if bundled and alias == "direct" else case) / "output.elf"
                    paths = [Path(f"{output}.png"), Path(f"{output}.desktop")]
                    target = paths[int(desktop)]
                    source = target if not bundled and alias == "direct" else case / "input.elf"
                    original = bytes(main_fixture())
                    source.write_bytes(original)
                    module = target if bundled and alias == "direct" else modules / "sample.prx"
                    module_original = bytes(guest_fixture(PLAIN_SITE))
                    module.write_bytes(module_original)
                    protected = module if bundled else source
                    if alias == "hardlink":
                        os.link(protected, target)
                    elif alias == "symlink":
                        target.symlink_to(protected)
                    previous_output = b"previous executable"
                    output.write_bytes(previous_output)
                    untouched = paths[int(not desktop)]
                    previous_auxiliary = b"previous auxiliary output"
                    untouched.write_bytes(previous_auxiliary)
                    registry_path = output.with_suffix(".registry.json")
                    previous_registry = b"previous registry"
                    registry_path.write_bytes(previous_registry)
                    options = ["--registry"] if registry else []
                    result = subprocess.run([str(relinker), *options, str(source), str(output)],
                                            capture_output=True, text=True, encoding="utf-8", timeout=20)
                    kind = "Desktop entry" if desktop else "Icon"
                    owner = "an input module" if bundled else "the input executable"
                    assert result.returncode == 2 and f"{kind} output would overwrite {owner}" in result.stderr, (result.stdout, result.stderr)
                    assert str(target) in result.stderr, result.stderr
                    assert source.read_bytes() == original and module.read_bytes() == module_original
                    assert output.read_bytes() == previous_output and untouched.read_bytes() == previous_auxiliary
                    assert registry_path.read_bytes() == previous_registry
                    assert target.read_bytes() == (module_original if bundled else original)
                    assert (sce_sys / "icon0.png").read_bytes() == image
                    assert not (output.parent / "app0").exists()


def main():
    relinker = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="anyps5-input-preservation-") as directory:
        work = Path(directory)
        check_executable_hardlinks(relinker, work)
        check_desktop_inputs(relinker, work)
        check_output_directory(relinker, work)
        check_registry_inputs(relinker, work)
        check_registry_inputs(relinker, work, needed=True)
        for bundled in (False, True):
            for alias in ("direct", "normalized", "hardlink", "symlink"):
                case = work / f"{bundled}-{alias}"
                case.mkdir()
                source = case / "input.elf"
                source.write_bytes(main_fixture())
                protected = source
                if bundled:
                    modules = case / "sce_module"
                    modules.mkdir()
                    protected = modules / "sample.prx"
                    protected.write_bytes(guest_fixture(PLAIN_SITE))
                output = protected
                if alias == "normalized":
                    (protected.parent / "unused").mkdir()
                    output = protected.parent / "unused" / ".." / protected.name
                elif alias == "hardlink":
                    output = case / "alias.elf"
                    os.link(protected, output)
                elif alias == "symlink":
                    output = case / "alias.elf"
                    output.symlink_to(protected)
                original = source.read_bytes()
                module_original = protected.read_bytes()
                arguments = [] if bundled else ["--skip-sce-module"]
                result = subprocess.run([str(relinker), *arguments, "--registry",
                                         str(source), str(output)],
                                        capture_output=True, text=True, encoding="utf-8", timeout=20)
                expected = "Executable output would overwrite an input module" if bundled else "Executable output would overwrite the input executable"
                if (result.returncode != 2 or expected not in result.stderr
                        or source.read_bytes() != original
                        or protected.read_bytes() != module_original
                        or output.read_bytes() != module_original
                        or output.with_suffix(".registry.json").exists()
                        or (output.parent / "app0").exists()):
                    raise AssertionError((bundled, alias, result.returncode,
                                          result.stdout, result.stderr))

        for existing in (False, True):
            case = work / f"valid-{existing}"
            case.mkdir()
            source = case / "input.elf"
            original = main_fixture()
            source.write_bytes(original)
            modules = case / "sce_module"
            modules.mkdir()
            module = modules / "sample.prx"
            module_original = guest_fixture(PLAIN_SITE)
            module.write_bytes(module_original)
            output = case / "output.elf"
            (case / "sce_sys").mkdir()
            image = png(1, 1)
            (case / "sce_sys" / "icon0.png").write_bytes(image)
            if existing:
                Path(f"{output}.png").write_bytes(b"previous icon")
                Path(f"{output}.desktop").write_bytes(b"previous desktop entry")
                output.write_bytes(b"previous output")
            result = subprocess.run([str(relinker), "--registry", str(source), str(output)],
                                    capture_output=True, text=True, encoding="utf-8", timeout=20)
            converted = case / "app0" / "sce_module" / "sample.prx.guest.prx"
            if (result.returncode != 0 or not output.read_bytes().startswith(b"\x7fELF")
                    or not converted.read_bytes().startswith(b"\x7fELF")
                    or not output.with_suffix(".registry.json").exists()
                    or source.read_bytes() != original or module.read_bytes() != module_original):
                raise AssertionError((existing, result.returncode, result.stdout, result.stderr))
            assert Path(f"{output}.png").read_bytes() == image
            assert Path(f"{output}.desktop").read_text(encoding="utf-8").startswith("[Desktop Entry]\n")
    print("Input preservation tests passed")


if __name__ == "__main__":
    main()
