from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

from package_firmware_artifacts import package_firmware  # noqa: E402


class FirmwarePackagingTests(unittest.TestCase):
    def test_packages_flash_images_hashes_and_command_from_flasher_args(self):
        with tempfile.TemporaryDirectory() as folder:
            base = Path(folder)
            build = base / "build"
            (build / "bootloader").mkdir(parents=True)
            (build / "partition_table").mkdir()
            (build / "bootloader" / "bootloader.bin").write_bytes(b"boot")
            (build / "partition_table" / "partition-table.bin").write_bytes(b"part")
            (build / "micropot_c5.bin").write_bytes(b"app")
            (build / "micropot_c5.elf").write_bytes(b"elf")
            (build / "flasher_args.json").write_text(json.dumps({
                "write_flash_args": ["--flash-mode", "dio", "--flash-size", "16MB"],
                "flash_files": {
                    "0x10000": "micropot_c5.bin",
                    "0x2000": "bootloader/bootloader.bin",
                    "0x8000": "partition_table/partition-table.bin",
                },
            }), encoding="utf-8")

            output = package_firmware(
                build, base / "out", commit="abc123", idf_version="v6.1.1", target="esp32c5",
            )
            command = (output / "flash-command.txt").read_text(encoding="utf-8")
            self.assertIn("write_flash --flash-mode dio --flash-size 16MB", command)
            self.assertLess(command.index("0x2000"), command.index("0x8000"))
            self.assertLess(command.index("0x8000"), command.index("0x10000"))
            self.assertIn("bootloader.bin", command)
            self.assertEqual((output / "micropot_c5.elf").read_bytes(), b"elf")
            expected = hashlib.sha256(b"app").hexdigest()
            self.assertIn(f"{expected}  micropot_c5.bin", (output / "SHA256SUMS").read_text(encoding="utf-8"))

    def test_rejects_missing_flash_image(self):
        with tempfile.TemporaryDirectory() as folder:
            build = Path(folder) / "build"
            build.mkdir()
            (build / "flasher_args.json").write_text(json.dumps({"flash_files": {"0x0": "missing.bin"}}), encoding="utf-8")
            with self.assertRaises(FileNotFoundError):
                package_firmware(build, Path(folder) / "out", commit="x", idf_version="y", target="esp32c5")


if __name__ == "__main__":
    unittest.main()
