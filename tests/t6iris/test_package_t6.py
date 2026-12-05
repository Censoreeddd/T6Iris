"""Exercise the T6 packager without running a game or compiling a Windows plugin."""
import hashlib
import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from zipfile import ZipFile

SOURCE = Path(os.environ.get("IRIS_SOURCE_ROOT", Path(__file__).resolve().parents[2]))
spec = importlib.util.spec_from_file_location("package_t6", SOURCE / "tools/release/package_t6.py")
packager = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packager)


class PackageTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.plugin = self.root / "t6/bin/Win32/Release/T6iris.Red32n"
        self.plugin.parent.mkdir(parents=True)
        # Only header fields are consumed. These fixture bytes cannot run.
        image = bytearray(160)
        image[:2] = b"MZ"
        struct.pack_into("<I", image, 60, 96)
        image[96:100] = b"PE\0\0"
        struct.pack_into("<H", image, 100, 0x14c)
        struct.pack_into("<HH", image, 118, 0x2000, 0x10b)
        self.plugin.write_bytes(image)
        self.version = self.root / "core/src/Version.hpp"
        self.version.parent.mkdir(parents=True)
        self.version.write_text('constexpr auto IWXMVM_VERSION = "1.3.4";')
        self.runtime = self.root / "original.zip"
        self.output = self.root / "community.zip"
        with ZipFile(self.runtime, "w") as z:
            for path in packager.REQUIRED:
                payload = "New in 1.3.4:\n- test" if path == "INSTALL.txt" else path
                z.writestr(path.replace("/", "\\"), payload)
            z.writestr("Plugins\\T6iris\\optional-tool.exe", b"template-owned optional runtime file")

    def test_normal_build_and_retry(self):
        run = subprocess.run([sys.executable, str(spec.origin), str(self.root), str(self.runtime),
                              str(self.output)], capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        with ZipFile(self.output) as z:
            self.assertEqual(z.read(packager.PLUGIN), self.plugin.read_bytes())
            self.assertEqual(z.read("Plugins/T6iris/optional-tool.exe"), b"template-owned optional runtime file")
            self.assertIn(hashlib.sha256(self.plugin.read_bytes()).hexdigest(), z.read(packager.BUILD_INFO).decode())
        old = self.output.read_bytes()
        with self.assertRaises(FileExistsError):
            packager.package(self.root, self.runtime, self.output)
        self.assertEqual(old, self.output.read_bytes())

    def test_wrong_release(self):
        self.version.write_text('constexpr auto IWXMVM_VERSION = "1.3.12";')
        with self.assertRaisesRegex(ValueError, "differ"):
            packager.package(self.root, self.runtime, self.output)
        self.assertFalse(self.output.exists())

    def test_wrong_architecture(self):
        image = bytearray(self.plugin.read_bytes())
        struct.pack_into("<H", image, 100, 0x8664)
        self.plugin.write_bytes(image)
        with self.assertRaisesRegex(ValueError, "x86"):
            packager.package(self.root, self.runtime, self.output)
        self.assertFalse(self.output.exists())

    def test_missing_required_file(self):
        with ZipFile(self.runtime, "w") as z:
            z.writestr("INSTALL.txt", "New in 1.3.4:")
        with self.assertRaisesRegex(ValueError, "missing"):
            packager.package(self.root, self.runtime, self.output)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
