"""Check the pinned ONNX Runtime package integration without network access."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


REPO = Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which("cmake"), "CMake required")
class OnnxRuntimeBuildTests(unittest.TestCase):
    def test_corrupt_archive_is_rejected_before_extraction(self):
        with tempfile.TemporaryDirectory(prefix="brockdj-ort-build-") as directory:
            root = Path(directory)
            archive = root / "invalid.nupkg"
            archive.write_bytes(b"corrupt package")
            build = root / "build"
            (root / "CMakeLists.txt").write_text(f'''
cmake_minimum_required(VERSION 3.28)
project(OnnxRuntimeArchiveCheck NONE)
include("{(REPO / "cmake/OnnxRuntime.cmake").as_posix()}")
''')
            result = subprocess.run(
                ["cmake", "-S", str(root), "-B", str(build),
                 f"-DBROCKDJ_ONNXRUNTIME_ARCHIVE={archive}"],
                text=True, capture_output=True, timeout=30,
            )
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("archive SHA-256 mismatch", result.stderr)
            self.assertEqual(list((build / "onnxruntime").iterdir()), [])


if __name__ == "__main__":
    unittest.main()
