#!/usr/bin/env python3
"""Owned TSV regressions for camera continuity, jitter separation and input bounds."""
import csv
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import camera_timing_report as camera


HEADER = ("sample t_ms controls renders present_before view views camera_input_hash view_hash "
          "camera_jitter_x camera_jitter_y record_jitter_x record_jitter_y mode_observed mode_main mode_sub").split()


def row(render, ms, view=0, views=1, input_hash=1, view_hash=2, jitter=0, **changes):
    result = {"sample": 0, "t_ms": ms, "controls": render, "renders": render,
              "present_before": render - 1, "view": view, "views": views,
              "camera_input_hash": f"{input_hash:016x}", "view_hash": f"{view_hash:016x}",
              "camera_jitter_x": jitter, "camera_jitter_y": -jitter,
              "record_jitter_x": jitter, "record_jitter_y": -jitter,
              "mode_observed": 1, "mode_main": 2, "mode_sub": 7}
    result.update(changes)
    return result


class CameraTimingTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / "timing-cameras.tsv"

    def write(self, rows, first_sample=1):
        with self.path.open("w", encoding="utf-8", newline="") as target:
            writer = csv.DictWriter(target, HEADER, delimiter="\t", lineterminator="\n")
            writer.writeheader()
            for sample, value in enumerate(rows, first_sample):
                writer.writerow(dict(value, sample=sample))

    def test_views_are_independent_and_jitter_alone_is_not_motion(self):
        rows = []
        for render in range(1, 4):
            rows += [row(render, (render - 1) * 10, view=0, views=2, jitter=render * 0.1),
                     row(render, (render - 1) * 10, view=1, views=2,
                         input_hash=10 if render == 1 else 11,
                         view_hash=20 if render == 1 else 21, jitter=render * 0.1)]
        self.write(rows)
        report = camera.analyze_camera(self.path)
        a, b = report["streams"]
        self.assertEqual(a["eligibleAdjacentIntervals"], 2)
        self.assertEqual(a["cameraStateChangePairs"], 0)
        self.assertEqual(a["jitterOnlyChangePairs"], 2)
        self.assertEqual(b["cameraStateChangePairs"], 1)
        self.assertEqual(b["cameraInputHashChanges"], 1)
        self.assertEqual(b["affineViewHashChanges"], 1)
        self.assertEqual(b["jitterOnlyChangePairs"], 1)
        self.assertAlmostEqual(a["measuredEligibleSeconds"], 0.02)
        self.assertIsNone(report["uniqueAnimationFPS"])
        self.assertIsNone(report["uniqueAnimationFramesPerSecond"])
        self.assertFalse(report["skeletalModelKnown"])
        self.assertFalse(report["combatFpsKnown"])
        json.dumps(report, allow_nan=False)

    def test_render_gaps_unknown_modes_view_changes_and_equal_times_break_pairs(self):
        rows = [row(1, 0), row(2, 10), row(4, 30), row(5, 40, mode_main=3),
                row(6, 50, mode_observed=0, mode_main=3), row(7, 60, mode_main=3)]
        for render, ms in [(8, 70), (9, 70), (10, 80)]:
            rows += [row(render, ms, view=view, views=2, mode_main=3) for view in (0, 1)]
        self.write(rows)
        report = camera.analyze_camera(self.path)
        a, b = report["streams"]
        self.assertEqual(a["eligibleAdjacentIntervals"], 2)
        self.assertEqual(a["eligibleContinuousSegments"], 2)
        self.assertEqual(a["rejectedAdjacentIntervals"], {
            "render-id-gap": 1, "mode-changed": 1, "mode-unobserved": 2,
            "view-count-changed": 1, "nonpositive-time-interval": 1})
        self.assertEqual(b["eligibleAdjacentIntervals"], 1)
        self.assertEqual(b["rejectedAdjacentIntervals"], {"nonpositive-time-interval": 1})

    def test_missing_view_does_not_bridge_that_stream_or_merge_views(self):
        rows = [row(1, 0, view=view, views=2) for view in (0, 1)]
        rows += [row(2, 10, view=0, views=2)]
        rows += [row(render, (render - 1) * 10, view=view, views=2)
                 for render in (3, 4) for view in (0, 1)]
        self.write(rows)
        report = camera.analyze_camera(self.path)
        self.assertEqual(report["counts"]["incompleteRenderGroups"], 1)
        self.assertEqual(report["counts"]["missingViewSamples"], 1)
        a, b = report["streams"]
        self.assertEqual(a["eligibleAdjacentIntervals"], 3)
        self.assertEqual(b["eligibleAdjacentIntervals"], 1)

    def test_invalid_and_backwards_rows_are_visible_and_never_bridged(self):
        for invalid in (row(2, 10, t_ms="nan"), row(2, -1),
                        row(2, 10, camera_input_hash="bad"), row(2, 10, controls=1 << 64)):
            with self.subTest(invalid=invalid):
                self.write([row(1, 0), invalid, row(3, 20), row(4, 30)])
                report = camera.analyze_camera(self.path)
                self.assertEqual(report["counts"]["invalidRows"], 1)
                self.assertEqual(report["counts"]["excludedRenderGroups"], 1)
                self.assertEqual(report["counts"]["sampleIdGapEvents"], 1)
                self.assertEqual(report["streams"][0]["eligibleAdjacentIntervals"], 1)
        self.write([row(1, 10), row(2, 9), row(3, 20), row(4, 30)])
        report = camera.analyze_camera(self.path)
        self.assertEqual(report["invalidRowReasons"], {"time or cumulative counter moved backwards": 1})
        self.assertEqual(report["streams"][0]["eligibleAdjacentIntervals"], 1)

    def test_duplicate_or_conflicting_render_metadata_excludes_both_sides(self):
        for middle in ([row(2, 10), row(2, 10, input_hash=3)],
                       [row(2, 10, views=2), row(2, 11, view=1, views=2)]):
            with self.subTest(middle=middle):
                self.write([row(1, 0)] + middle + [row(3, 20), row(4, 30)])
                report = camera.analyze_camera(self.path)
                self.assertEqual(report["counts"]["excludedRenderGroups"], 1)
                self.assertEqual(report["counts"]["excludedAmbiguousRows"], 2)
                self.assertEqual(report["streams"][0]["eligibleAdjacentIntervals"], 1)
                self.assertTrue(report["firstProblems"])

    def test_ring_prefix_and_observer_losses_are_reported_without_inventing_overwrite(self):
        self.write([row(500, 0), row(501, 10), row(502, 20)], first_sample=100)
        report = camera.analyze_camera(self.path)
        self.assertEqual(report["loss"]["leadingSampleIdsAbsent"], 99)
        self.assertIsNone(report["loss"]["observerOverwrittenRows"])
        metadata = {"camera_timing": {"enabled": True, "samples": 102, "ringRows": 3,
                    "overwrittenRows": 99, "invalidSamples": 7, "callsRejected": 2,
                    "allocationFailed": False, "ioFailed": False}}
        (self.path.parent / "boot_run.json").write_text(json.dumps(metadata), encoding="utf-8")
        report = camera.analyze_camera(self.path)
        self.assertTrue(report["loss"]["prefixMatchesReportedOverwrite"])
        self.assertEqual(report["loss"]["observerInvalidSamples"], 7)
        self.assertEqual(report["loss"]["observerRejectedCalls"], 2)
        metadata["camera_timing"]["overwrittenRows"] = 0
        (self.path.parent / "boot_run.json").write_text(json.dumps(metadata), encoding="utf-8")
        self.assertFalse(camera.analyze_camera(self.path)["loss"]["prefixMatchesReportedOverwrite"])

    def test_input_bounds_and_header_errors_fail_closed(self):
        self.write([row(1, 0), row(2, 10)])
        for constant, limit in [("MAX_ROWS", 1), ("MAX_FILE_BYTES", 32), ("MAX_LINE_BYTES", 16)]:
            with self.subTest(constant=constant), patch.object(camera, constant, limit):
                with self.assertRaises(ValueError):
                    camera.analyze_camera(self.path)
        self.path.write_text("sample\tt_ms\n1\t0\n", encoding="utf-8")
        with self.assertRaises(ValueError):
            camera.analyze_camera(self.path)

    def test_invalid_diagnostics_are_capped_and_metadata_cannot_change_eligibility(self):
        self.write([row(i, i * 10, view=-1) for i in range(1, 25)])
        report = camera.analyze_camera(self.path)
        self.assertEqual(report["counts"]["invalidRows"], 24)
        self.assertEqual(len(report["firstProblems"]), camera.MAX_PROBLEMS)
        self.assertEqual(report["streams"], [])
        self.assertEqual(report["status"], "no-eligible-camera-intervals")
        self.write([row(i, f"bad-number-{i}") for i in range(1, 25)])
        report = camera.analyze_camera(self.path)
        self.assertEqual(report["invalidRowReasons"], {"invalid floating-point number": 24})
        self.assertEqual(len(report["firstProblems"]), camera.MAX_PROBLEMS)
        self.write([])
        (self.path.parent / "boot_run.json").write_text('{"camera_timing":{"overwrittenRows":-1}}', encoding="utf-8")
        report = camera.analyze_camera(self.path)
        self.assertIn("error", report["observerMetadata"])
        self.assertEqual(report["counts"]["inputRows"], 0)
        self.assertIsNone(report["uniqueAnimationFPS"])


if __name__ == "__main__":
    unittest.main()
