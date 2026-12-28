#!/usr/bin/env python3
"""Report independent B1 counters; never infer animation FPS from present/hash counts.

    python scripts/recomp/timing_report.py SESSION --from-present 1800 --to-present 3000

Present selection uses inclusive stream-present attempt IDs. Rates use cumulative
counter differences between the first and last selected returned-present rows:
the measured interval is (first boundary, last boundary]. Mode IDs remain numeric.
Optional frame-content.tsv hashes describe sampled RGBA bytes, including TAA and
jitter, and synchronous readback/hash overhead; they do not prove animation FPS.
Tutorial clock ratios use deduplicated, continuous phase-3 lesson samples only;
their timestamps are the first phase row exposing a cached callback value.
Input is bounded to 64 MiB and 131,072 data rows per TSV, with 16 KiB per line.
"""
import argparse
import csv
import json
import math
from pathlib import Path
import re
import statistics
import sys


MAX_FILE_BYTES = 64 * 1024 * 1024
MAX_ROWS = 131072
MAX_LINE_BYTES = 16384
COUNTERS = {
    "controlEntries": "controls",
    "renderEntries": "renders",
    "taskDisplayEntries": "task_displays",
    "taskPostDisplayEntries": "task_post_displays",
    "engineTickSamples": "tick_samples",
    "requestedEngineTicks": "engine_ticks_sum",
    "presentAttempts": "present_attempts",
    "presentApiSuccesses": "present_api_successes",
    "presentFailures": "present_failures",
}
TIMING_INTS = set(COUNTERS.values()) | {
    "event", "last_engine_ticks", "ticks_refreshed", "present_status",
    "mode_observed", "mode_main", "mode_sub", "tutorial_observed",
    "tutorial_control", "tutorial_phase", "tutorial_step",
}
TIMING_FLOATS = {"t_ms", "tutorial_dt_s", "tutorial_seconds_left"}
HASH_INTS = {"present", "width", "height"}
HASH_FLOATS = {"wall_ms", "readback_and_hash_ms"}


def finite(text):
    value = float(text)
    if not math.isfinite(value):
        raise ValueError("non-finite number")
    return value


def bounded_tsv(path, ints, floats, strings=()):
    if path.stat().st_size > MAX_FILE_BYTES:
        raise ValueError(f"{path.name}: exceeds {MAX_FILE_BYTES}-byte input limit")
    required = set(ints) | set(floats) | set(strings)
    with path.open(encoding="utf-8-sig", newline="") as source:
        def lines():
            for line_number, line in enumerate(source, 1):
                if len(line.encode("utf-8")) > MAX_LINE_BYTES:
                    raise ValueError(f"{path.name}:{line_number}: line too long")
                yield line
        reader = csv.DictReader(lines(), delimiter="\t")
        if not required.issubset(reader.fieldnames or ()):
            raise ValueError(f"{path.name}: missing columns {sorted(required - set(reader.fieldnames or ()))}")
        for number, raw in enumerate(reader, 1):
            if number > MAX_ROWS:
                raise ValueError(f"{path.name}: exceeds {MAX_ROWS}-row input limit")
            try:
                if None in raw or any(raw.get(key) is None for key in required):
                    raise ValueError("incomplete row")
                row = {key: int(raw[key]) for key in ints}
                row.update({key: finite(raw[key]) for key in floats})
                row.update({key: raw[key] for key in strings})
            except (ValueError, TypeError) as error:
                raise ValueError(f"{path.name}:{number + 1}: {error}") from error
            yield row


def tutorial_sample(row):
    if not row["tutorial_observed"]:
        return None
    return {
        "sampleControl": row["tutorial_control"], "phaseId": row["tutorial_phase"],
        "stepId": row["tutorial_step"], "callbackDtSeconds": row["tutorial_dt_s"],
        "secondsLeft": row["tutorial_seconds_left"],
        "meaning": "cached original tutorial callback; not world time",
    }


class LessonClockSamples:
    """Keep one first-visible observation per cached tutorial callback control."""

    def __init__(self):
        self.samples = []
        self.cached_rows = self.duplicate_rows = 0

    def observe(self, row):
        if not row["tutorial_observed"]:
            return
        self.cached_rows += 1
        control = row["tutorial_control"]
        values = (row["tutorial_phase"], row["tutorial_step"],
                  row["tutorial_dt_s"], row["tutorial_seconds_left"])
        if self.samples:
            previous = self.samples[-1]
            if control < previous["control"]:
                raise ValueError("timing-phases.tsv: cached tutorial control went backwards")
            if control == previous["control"]:
                self.duplicate_rows += 1
                # Multiple different callbacks in one control cannot be separated
                # by B1's cache identifier. Exclude that control, not just one row.
                if values != previous["values"]:
                    previous["conflicting"] = True
                return
        self.samples.append({"control": control, "firstVisibleMs": row["t_ms"],
                             "values": values, "conflicting": False})

    def report(self, start_ms, end_ms):
        samples = [sample for sample in self.samples
                   if start_ms <= sample["firstVisibleMs"] <= end_ms]
        rejected = {}
        intervals = segments = 0
        wall_seconds = timer_drop = callback_dt = 0.0
        accepted_end = None
        for previous, current in zip(samples, samples[1:]):
            phase_a, step_a, dt_a, left_a = previous["values"]
            phase_b, step_b, dt_b, left_b = current["values"]
            duration = (current["firstVisibleMs"] - previous["firstVisibleMs"]) / 1000.0
            drop = left_a - left_b
            reason = None
            if previous["conflicting"] or current["conflicting"]:
                reason = "conflicting-callbacks-in-one-control"
            elif phase_a != 3 or phase_b != 3:
                reason = "outside-active-lesson-phase"
            elif step_a != step_b:
                reason = "lesson-step-transition"
            elif not all(math.isfinite(value) for value in (dt_a, dt_b, left_a, left_b, duration, drop)):
                reason = "non-finite-lesson-value"
            elif dt_a <= 0 or dt_b <= 0:
                reason = "nonpositive-callback-dt"
            elif left_a <= 0 or left_b <= 0:
                reason = "zero-or-negative-seconds-left"
            elif current["control"] != previous["control"] + 1:
                reason = "unobserved-callback-control-gap"
            elif duration <= 0:
                reason = "nonpositive-qpc-interval"
            elif drop < 0:
                reason = "timer-reset-or-increase"
            elif drop == 0:
                reason = "timer-not-decreasing"
            if reason is not None:
                rejected[reason] = rejected.get(reason, 0) + 1
                accepted_end = None
                continue
            if accepted_end != previous["control"]:
                segments += 1
            accepted_end = current["control"]
            intervals += 1
            wall_seconds += duration
            timer_drop += drop
            # Seconds-left is sampled at entry, BEFORE the original subtraction.
            # Its decrease to the next entry belongs to the preceding callback.
            callback_dt += dt_a
        if not all(math.isfinite(value) for value in (wall_seconds, timer_drop, callback_dt)):
            raise ValueError("lesson clock aggregate overflow")
        return {
            "status": ("measured" if intervals else "no-eligible-lesson-intervals" if samples
                       else "no-observed-tutorial-samples-in-selection"),
            "scope": "original tutorial phase-3 lesson clock only; not universal world time",
            "worldTimeKnown": False,
            "inputCachedRows": self.cached_rows,
            "inputDuplicateCachedRowsIgnored": self.duplicate_rows,
            "selectedUniqueCallbackControls": len(samples),
            "selectedConflictingCallbackControls": sum(sample["conflicting"] for sample in samples),
            "acceptedAdjacentIntervals": intervals,
            "acceptedContinuousSegments": segments,
            "rejectedAdjacentIntervals": rejected,
            "measuredQpcSeconds": wall_seconds if intervals else None,
            "measuredLessonTimerDropSeconds": timer_drop if intervals else None,
            "lessonTimerSecondsPerQpcSecond": timer_drop / wall_seconds if intervals else None,
            "precedingCallbackDtSeconds": callback_dt if intervals else None,
            "callbackDtSecondsPerQpcSecond": callback_dt / wall_seconds if intervals else None,
            "lessonTimerDropPerCallbackDtSecond": timer_drop / callback_dt if intervals else None,
            "timestampSource": "QPC-derived t_ms of first phase row exposing each new tutorial_control",
            "limitations": [
                "The cache has no callback-entry QPC timestamp; phase-boundary latency affects short intervals.",
                "Only consecutive callback controls in phase 3, same step, with positive dt/seconds-left and decreasing timer are included.",
                "Phase/step changes, resets, zero/stalled timers, nonpositive dt, conflicting controls and gaps break intervals; disjoint accepted durations are summed.",
                "The timer is observed before its callback subtraction, so callback-dt totals use each accepted interval's preceding sample.",
                "No ratio establishes normal speed for other gameplay timers, input, audio, camera or animation.",
            ],
        }


def timing_selection(path, lower, upper):
    first = last = previous = None
    selected = total = 0
    modes = set()
    lesson_clock = LessonClockSamples()
    first_tutorial = last_tutorial = None
    for row in bounded_tsv(path, TIMING_INTS, TIMING_FLOATS, {"phase"}):
        total += 1
        if previous is not None:
            if row["event"] <= previous["event"] or row["t_ms"] < previous["t_ms"]:
                raise ValueError("timing-phases.tsv: event/time order went backwards")
            if any(row[key] < previous[key] for key in COUNTERS.values()):
                raise ValueError("timing-phases.tsv: cumulative counter went backwards")
        previous = row
        lesson_clock.observe(row)
        if row["phase"] not in {"present-ok", "present-failed"}:
            continue
        if not lower <= row["present_attempts"] <= upper:
            continue
        if first is None:
            first = row
        last = row
        selected += 1
        if row["mode_observed"]:
            modes.add((row["mode_main"], row["mode_sub"]))
        sample = tutorial_sample(row)
        if sample is not None:
            if first_tutorial is None:
                first_tutorial = sample
            last_tutorial = sample
    if selected < 2:
        raise ValueError("fewer than two returned-present boundaries in selection")
    seconds = (last["t_ms"] - first["t_ms"]) / 1000.0
    if seconds <= 0:
        raise ValueError("selection has no positive measured duration")
    deltas = {name: last[column] - first[column] for name, column in COUNTERS.items()}
    return {
        "inputRows": total,
        "firstPresentAttempt": first["present_attempts"],
        "lastPresentAttempt": last["present_attempts"],
        "selectedReturnedPresentRows": selected,
        "firstPhaseEvent": first["event"], "lastPhaseEvent": last["event"],
        "startMs": first["t_ms"], "endMs": last["t_ms"], "durationSeconds": seconds,
        "rateInterval": "cumulative counter difference over (first returned present, last returned present]",
        "countsInRateInterval": deltas,
        "ratesPerSecond": {name: count / seconds for name, count in deltas.items()},
        "observedModeIdsAtPresentBoundaries": [
            {"mainId": main, "subId": sub, "label": None} for main, sub in sorted(modes)
        ],
        "firstCachedTutorialSample": first_tutorial,
        "lastCachedTutorialSample": last_tutorial,
        "lessonClock": lesson_clock.report(first["t_ms"], last["t_ms"]),
    }


def content_selection(path, lower, upper):
    if not path.exists():
        return {"available": False, "selectedSamples": 0, "uniqueAnimationFramesPerSecond": None}
    total = 0
    selected = []
    previous = None
    for row in bounded_tsv(path, HASH_INTS, HASH_FLOATS, {"rgba_fnv1a64"}):
        total += 1
        if previous is not None and (row["present"] <= previous["present"] or row["wall_ms"] < previous["wall_ms"]):
            raise ValueError("frame-content.tsv: present/time order went backwards")
        if not re.fullmatch(r"[0-9a-fA-F]{16}", row["rgba_fnv1a64"]):
            raise ValueError("frame-content.tsv: invalid 64-bit RGBA hash")
        previous = row
        if lower <= row["present"] <= upper:
            selected.append(row)
    result = {
        "available": True, "inputSamples": total, "selectedSamples": len(selected),
        "rawHashAlgorithm": "FNV-1a-64 of full RGBA readback",
        "uniqueAnimationFramesPerSecond": None, "provesUniqueAnimationFrames": False,
        "benchmarkEligible": False,
        "limitations": [
            "Distinct bytes may reflect TAA jitter, noise, UI or other changes; they do not prove distinct animation states.",
            "Synchronous readback and hashing perturb timing; this is content evidence, not a benchmark.",
            "Hash changes compare adjacent sampled rows; they do not establish GPU completion or physical scanout.",
        ],
    }
    if selected:
        hashes = [row["rgba_fnv1a64"].lower() for row in selected]
        costs = [row["readback_and_hash_ms"] for row in selected]
        result.update({
            "firstPresent": selected[0]["present"], "lastPresent": selected[-1]["present"],
            "sampleSpanSeconds": (selected[-1]["wall_ms"] - selected[0]["wall_ms"]) / 1000.0,
            "rawDistinctHashes": len(set(hashes)),
            "adjacentSamplePairs": len(hashes) - 1,
            "adjacentSampleHashChanges": sum(a != b for a, b in zip(hashes, hashes[1:])),
            "nonconsecutiveSamplePairs": sum(b["present"] != a["present"] + 1 for a, b in zip(selected, selected[1:])),
            "dimensions": [{"width": width, "height": height} for width, height in sorted({(row["width"], row["height"]) for row in selected})],
            "readbackAndHashMs": {"mean": statistics.mean(costs), "median": statistics.median(costs), "min": min(costs), "max": max(costs)},
        })
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("session", type=Path)
    parser.add_argument("--from-present", type=int, default=0)
    parser.add_argument("--to-present", type=int, default=(1 << 63) - 1)
    args = parser.parse_args()
    if args.from_present < 0 or args.to_present < args.from_present:
        parser.error("present bounds must be nonnegative and ordered")
    try:
        report = {
            "schema": "fgoac.timing-analysis/1", "session": str(args.session),
            "requestedPresentRangeInclusive": {"from": args.from_present, "to": args.to_present},
            "timing": timing_selection(args.session / "timing-phases.tsv", args.from_present, args.to_present),
            "frameContent": content_selection(args.session / "frame-content.tsv", args.from_present, args.to_present),
            "worldTimeKnown": False, "gpuCompletionKnown": False, "highFpsProven": False,
            "limitations": [
                "Control/render/display counts are original function entries, not independently verified completed simulation steps.",
                "Engine ticks are fresh requested integer ticks; stale paused samples are excluded by the source observer.",
                "Present API success does not establish GPU completion, physical scanout or distinct animation frames.",
                "Numeric mode IDs are reported without inferred scene names; no scene or high-FPS claim is made.",
            ],
            "inputLimits": {"bytesPerTsv": MAX_FILE_BYTES, "dataRowsPerTsv": MAX_ROWS, "bytesPerLine": MAX_LINE_BYTES},
        }
    except (OSError, ValueError, csv.Error) as error:
        print(f"timing_report: {error}", file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
