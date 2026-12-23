from pathlib import Path
from unittest import mock
import json
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "translator"))
import package_native_app as tool


class Package(unittest.TestCase):
    def test_makes_a_bundle_without_a_vulkan_sdk(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            relinked, game, libs, app = root / "relinked", root / "game", root / "libs", root / "Title.app"
            for folder in (relinked, game / "sce_sys", libs):
                folder.mkdir(parents=True)
            (relinked / "eboot").write_bytes(b"program")
            (game / "eboot.bin").write_bytes(b"\x7fELF")
            (game / "sce_sys/param.json").write_text(json.dumps({"titleId": "TEST00001"}))
            (libs / "libc.prx").write_bytes(b"library")
            command = ["package_native_app.py", "--eboot", str(game / "eboot.bin"), "--game", str(game), "--libs", str(libs), str(app)]
            with mock.patch.object(sys, "argv", command), mock.patch.object(tool, "build_executable", return_value=relinked):
                tool.main()
            macos = app / "Contents/MacOS"
            self.assertEqual((macos / "eboot").read_bytes(), b"program")
            self.assertEqual([path.name for path in (macos / "libs").iterdir()], ["libc.prx"])
            self.assertTrue((macos / "app0/sce_sys/param.json").is_file())


if __name__ == "__main__":
    unittest.main()
