"""Convert an input and write an output whose path exceeds 260 characters."""

from pathlib import Path
import subprocess
import sys
import tempfile

from test_guest_intel_trampolines import main_fixture


def main():
    relinker = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="anyps5-long-path-") as directory:
        work = Path(directory).joinpath(*["long-path-component-" + "x" * 40] * 5)
        work.mkdir(parents=True)
        source = work / "input.elf"
        source.write_bytes(main_fixture())
        output = work / "output.elf"
        assert len(str(output)) > 260, output
        result = subprocess.run([str(relinker), "--skip-sce-module", str(source), str(output)],
                                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=20)
        assert result.returncode == 0 and output.is_file(), result
    print("Long path tests passed")


if __name__ == "__main__":
    main()
