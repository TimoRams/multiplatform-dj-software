"""Exercise the platform gate against real CTest exit codes and JUnit reports."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


RUNNER = Path(__file__).resolve().parents[2] / "scripts/ci/run_ctest.py"


class PlatformChecks(unittest.TestCase):
    def run_checks(self, *tests, ref="refs/heads/main"):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "CMakePresets.json").write_text(json.dumps({
                "version": 6,
                "configurePresets": [{"name": "fixture", "binaryDir": tmp}],
                "testPresets": [{"name": "fixture", "configurePreset": "fixture"}],
            }))
            (root / "CMakeLists.txt").touch()
            (root / "CTestTestfile.cmake").write_text("\n".join(tests))
            result = subprocess.run(
                [sys.executable, str(RUNNER), "fixture"], cwd=root,
                env=dict(os.environ, CI_BUILD_DIR=tmp, GITHUB_REF=ref,
                         GITHUB_OUTPUT=str(root / "outputs"),
                         GITHUB_STEP_SUMMARY=str(root / "summary")),
                text=True, capture_output=True, timeout=30)
            if tests:
                self.assertTrue((root / "Testing/platform.xml").exists(), result.stderr)
            if "::warning" in result.stdout:
                self.assertIn("diagnostics=true", (root / "outputs").read_text())
                self.assertIn("Warnings", (root / "summary").read_text())
            return result

    failure = 'add_test(ui_layout /bin/sh -c "echo FAIL: layout; exit 1")'

    def test_presentation_assertion_warns(self):
        result = self.run_checks(self.failure, 'add_test(audio /usr/bin/true)')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("::warning", result.stdout)

    def test_tag_is_strict(self):
        self.assertNotEqual(self.run_checks(self.failure, ref="refs/tags/v1").returncode, 0)

    def test_other_failures_block_even_with_warning(self):
        for name in ("qml_component", "deck_audio_graph", "future_test"):
            with self.subTest(name=name):
                result = self.run_checks(self.failure, self.failure.replace("ui_layout", name))
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("::error", result.stdout)

    def test_empty_missing_timeout_and_unexpected_exit_block(self):
        for tests in [(), ('add_test(ui_layout /missing/binary)',),
                      ('add_test(ui_layout /usr/bin/false)',),
                      ('add_test(ui_layout /bin/sh -c "echo FAIL: layout; sleep 3")',
                       'set_tests_properties(ui_layout PROPERTIES TIMEOUT 1)')]:
            with self.subTest(tests=tests):
                self.assertNotEqual(self.run_checks(*tests).returncode, 0)
