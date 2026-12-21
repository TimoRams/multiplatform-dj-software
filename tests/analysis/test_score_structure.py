"""Offline evaluation tests, without audio, third-party packages or model files."""
from pathlib import Path
import runpy
import unittest

score = runpy.run_path(str(Path(__file__).resolve().parents[2] / "scripts/analysis/score-structure.py"))["score_key_regions"]


def region(start, end, root, minor=False):
    return dict(start=start, end=end, root=root, minor=minor)


class LocalKeyScore(unittest.TestCase):
    def test_partial_coverage(self):
        labels = [dict(start=1, end=5, key="C major"), dict(start=7, end=9, key="N")]
        actual = score(labels, [region(0, 3, 0), region(4, 8, 9, True)])
        self.assertEqual(actual["annotatedSeconds"], 6)
        self.assertEqual(actual["knownCoverage"], .75)
        self.assertEqual(actual["exact"], .5)
        self.assertAlmostEqual(actual["weighted"], 2.3/4)
        self.assertEqual(actual["unknownAccuracy"], .5)
        self.assertEqual(actual["directChanges"]["1.0"]["extra"], 0)

    def test_change_boundary(self):
        labels = [dict(start=0, end=16, key="8B"), dict(start=16, end=32, key="G")]
        actual = score(labels, [region(0, 18, 0), region(18, 32, 7)])
        self.assertEqual(actual["directChanges"]["1.0"]["missing"], 1)
        self.assertEqual(actual["directChanges"]["4.0"]["f1"], 1)
        self.assertEqual(actual["exact"], 30/32)

    def test_invalid_and_empty(self):
        with self.assertRaises(ValueError):
            score([], [region(0, 5, 0), region(4, 6, 1)])
        with self.assertRaises(ValueError):
            score([], [region(0, 5, 12)])
        self.assertIsNone(score([], [])["exact"])


if __name__ == "__main__":
    unittest.main()
