"""Exercise the actual merger with small inputs, including paths with spaces."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class MergeFlashTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="xiaozhi packaging ")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.build = self.root / "custom build"
        for directory in ("tools", "components/ui/fonts", "custom build/bootloader",
                          "custom build/partition_table", "custom build/srmodels",
                          "idf/components/spiffs"):
            (self.root / directory).mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / "tools/merge_flash.sh", self.root / "tools/merge_flash.sh")
        shutil.copyfile(ROOT / "tools/partitions.csv", self.root / "tools/partitions.csv")
        (self.build / "bootloader/bootloader.bin").write_bytes(b"\xe9BOOT")
        (self.build / "partition_table/partition-table.bin").write_bytes(b"\xaa\x50PART")
        (self.build / "LinTOS.bin").write_bytes(b"\xe9APP" * 64)
        self.model = b"wake-model-regression" * 100
        (self.build / "srmodels/srmodels.bin").write_bytes(self.model)
        (self.root / "components/ui/fonts/font_zh.bin").write_bytes(b"FONT24")
        (self.root / "components/ui/fonts/font_zh16.bin").write_bytes(b"FONT16")
        # Only the SPIFFS generator is stubbed; the real merger is invoked below.
        (self.root / "idf/components/spiffs/spiffsgen.py").write_text(
            "import pathlib,sys\n"
            "pathlib.Path(sys.argv[-1]).write_bytes(b'SPIFFS')\n", encoding="utf-8")
        self.output = self.root / "dist/merged_16mb.bin"

    def merge(self):
        env = dict(os.environ, IDF_PATH=str(self.root / "idf"),
                   BUILD_DIR=str(self.build), PYTHON=shutil.which("python3"),
                   IDF_PYTHON_ENV_PATH="/nonexistent", LINTOS_BAKE_LUA_APPS="0")
        return subprocess.run(["bash", str(self.root / "tools/merge_flash.sh")],
                              env=env, capture_output=True, text=True)

    def test_complete_image_contains_model_fonts_and_empty_user_partitions(self):
        result = self.merge()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        data = self.output.read_bytes()
        self.assertEqual(len(data), 16 * 1024 * 1024)
        self.assertEqual(data[0xFA0000:0xFA0000 + len(self.model)], self.model)
        self.assertEqual(data[0x960000:0x960006], b"FONT24")
        self.assertEqual(data[0x9E0000:0x9E0006], b"FONT16")
        self.assertEqual(data[0x10000:0x50000], b"\xff" * 0x40000)

    def test_missing_model_does_not_replace_previous_output(self):
        (self.build / "srmodels/srmodels.bin").unlink()
        self.output.parent.mkdir()
        self.output.write_bytes(b"previous-package")
        result = self.merge()
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertEqual(self.output.read_bytes(), b"previous-package")

    def test_oversized_model_is_rejected(self):
        (self.build / "srmodels/srmodels.bin").write_bytes(b"M" * (0x60000 + 1))
        result = self.merge()
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
