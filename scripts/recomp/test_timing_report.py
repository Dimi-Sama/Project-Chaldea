#!/usr/bin/env python3
"""Data-only regression checks for cached tutorial-clock interval semantics."""
import unittest

from timing_report import LessonClockSamples


def sample(control, ms, left, dt=0.01, phase=3, step=1):
    return {"tutorial_observed": 1, "tutorial_control": control, "t_ms": ms,
            "tutorial_phase": phase, "tutorial_step": step,
            "tutorial_dt_s": dt, "tutorial_seconds_left": left}


class LessonClockTests(unittest.TestCase):
    def test_duplicates_do_not_add_duration_or_dt_and_dt_is_preceding(self):
        clock = LessonClockSamples()
        for row in [sample(1, 0, 10, 0.01), sample(1, 5, 10, 0.01),
                    sample(2, 10, 9.99, 0.02), sample(2, 15, 9.99, 0.02),
                    sample(3, 30, 9.97, 0.30)]:
            clock.observe(row)
        report = clock.report(0, 30)
        self.assertEqual(report["acceptedAdjacentIntervals"], 2)
        self.assertEqual(report["acceptedContinuousSegments"], 1)
        self.assertEqual(report["inputDuplicateCachedRowsIgnored"], 2)
        self.assertAlmostEqual(report["measuredQpcSeconds"], 0.03)
        self.assertAlmostEqual(report["precedingCallbackDtSeconds"], 0.03)
        self.assertAlmostEqual(report["lessonTimerSecondsPerQpcSecond"], 1)
        self.assertAlmostEqual(report["lessonTimerDropPerCallbackDtSecond"], 1)
        self.assertFalse(report["worldTimeKnown"])

    def test_reset_zero_phase_step_and_pause_break_intervals(self):
        clock = LessonClockSamples()
        rows = [sample(1, 0, 1), sample(2, 10, 2), sample(3, 20, 1.99),
                sample(4, 30, 0), sample(5, 40, 1.98),
                sample(6, 50, 1.97, phase=4), sample(7, 60, 1.96),
                sample(8, 70, 1.95, step=2), sample(9, 80, 1.94, dt=0, step=2),
                sample(10, 90, 1.93, step=2), sample(11, 100, 1.92, step=2)]
        for row in rows:
            clock.observe(row)
        report = clock.report(0, 100)
        self.assertEqual(report["acceptedAdjacentIntervals"], 2)
        self.assertEqual(report["acceptedContinuousSegments"], 2)
        self.assertAlmostEqual(report["measuredQpcSeconds"], 0.02)
        self.assertAlmostEqual(report["measuredLessonTimerDropSeconds"], 0.02)
        self.assertEqual(report["rejectedAdjacentIntervals"], {
            "timer-reset-or-increase": 1, "zero-or-negative-seconds-left": 2,
            "outside-active-lesson-phase": 2, "lesson-step-transition": 1,
            "nonpositive-callback-dt": 2,
        })

    def test_conflicting_controls_gaps_and_old_cache_are_not_bridged(self):
        clock = LessonClockSamples()
        for row in [sample(1, 0, 1), sample(1, 9, 1), sample(2, 10, 0.99),
                    sample(2, 11, 0.98), sample(3, 20, 0.98),
                    sample(4, 30, 0.97), sample(6, 50, 0.96)]:
            clock.observe(row)
        report = clock.report(9, 50)
        self.assertEqual(report["selectedUniqueCallbackControls"], 4)
        self.assertEqual(report["selectedConflictingCallbackControls"], 1)
        self.assertEqual(report["acceptedAdjacentIntervals"], 1)
        self.assertEqual(report["rejectedAdjacentIntervals"], {
            "conflicting-callbacks-in-one-control": 1,
            "unobserved-callback-control-gap": 1,
        })
        # A repeated row visible inside the selection cannot make the callback
        # first observed at t=0 into a new sample at t=9.
        self.assertIsNone(clock.report(9, 10)["lessonTimerSecondsPerQpcSecond"])

    def test_no_data_stalled_and_nonfinite_samples_have_no_ratio(self):
        clock = LessonClockSamples()
        empty = clock.report(0, 100)
        self.assertEqual(empty["status"], "no-observed-tutorial-samples-in-selection")
        self.assertIsNone(empty["lessonTimerSecondsPerQpcSecond"])
        for row in [sample(1, 0, 1), sample(2, 10, 1),
                    sample(3, 20, 0.99, dt=float("nan"))]:
            clock.observe(row)
        report = clock.report(0, 20)
        self.assertEqual(report["status"], "no-eligible-lesson-intervals")
        self.assertIsNone(report["lessonTimerSecondsPerQpcSecond"])
        self.assertEqual(report["rejectedAdjacentIntervals"], {
            "timer-not-decreasing": 1, "non-finite-lesson-value": 1,
        })


if __name__ == "__main__":
    unittest.main()
