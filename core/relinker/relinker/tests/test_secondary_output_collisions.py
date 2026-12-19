import itertools
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_guest_intel_trampolines import main_fixture
from test_output_collisions import prepare


def prepare_secondary(case):
    command, paths, inputs = prepare(case)
    options = []
    for name in ("secondary-one", "secondary-two"):
        source = case / f"{name}.bin"
        source.write_bytes(main_fixture())
        inputs[source] = source.read_bytes()
        options.extend(["--executable", source.name])
        paths[name] = case / f"{source.name}{paths['executable'].suffix}"
        paths[f"{name}-registry"] = case / f"{source.name}.registry.json"
        paths[f"{name}-needed"] = case / f"{source.name}.needed.json"
    icon = case / "sce_sys/icon0.png"
    inputs[icon] = icon.read_bytes()
    return [*command[:-2], *options, *command[-2:]], paths, inputs


def main():
    relinker = Path(sys.argv[1]).resolve()
    secondary = {"secondary-one", "secondary-two"}
    checked = 0
    with tempfile.TemporaryDirectory(prefix="anyps5-secondary-collisions-") as directory:
        work = Path(directory)
        case = work / "control"
        command, paths, inputs = prepare_secondary(case)
        links = case / "separate-links"
        links.mkdir()
        for name, path in paths.items():
            path.write_bytes(b"previous output")
            os.link(path, links / name)
        result = subprocess.run([str(relinker), *command], cwd=case,
                                capture_output=True, text=True, timeout=20)
        assert result.returncode == 0, (result.stdout, result.stderr)
        for name in ("executable", "module", *sorted(secondary)):
            assert paths[name].read_bytes().startswith(b"\x7fELF"), paths[name]
        for name, path in paths.items():
            if "registry" in name or "needed" in name:
                json.loads(path.read_text())
        for path, original in inputs.items():
            assert path.read_bytes() == original, path
        assert not list(case.rglob(".anyps5-output-identity-*"))

        for first, second in itertools.combinations(paths, 2):
            if not secondary.intersection((first, second)):
                continue
            case = work / f"{first}-{second}"
            command, outputs, inputs = prepare_secondary(case)
            previous = b"previous output"
            outputs[first].write_bytes(previous)
            os.link(outputs[first], outputs[second])
            for name, path in outputs.items():
                if name not in (first, second):
                    path.write_bytes(previous)
            result = subprocess.run([str(relinker), *command], cwd=case,
                                    capture_output=True, text=True, timeout=20)
            assert result.returncode == 2 and "Output paths collide" in result.stderr, (
                first, second, result.returncode, result.stdout, result.stderr)
            for path in outputs.values():
                assert path.read_bytes() == previous, path
            for path, original in inputs.items():
                assert path.read_bytes() == original, path
            assert not list(case.rglob(".anyps5-output-identity-*"))
            checked += 1
    print(f"Secondary output collision tests passed: {checked} hard-link pairs and identity controls")


if __name__ == "__main__":
    main()
