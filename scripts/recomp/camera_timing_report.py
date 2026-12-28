#!/usr/bin/env python3
"""Analyze caller-restricted camera observations, independently of projection jitter.

    python scripts/recomp/camera_timing_report.py SESSION_OR_TIMING_CAMERAS_TSV

Only the same view ordinal in consecutive render IDs, with positive elapsed time,
the same view count and the same observed mode, forms an eligible comparison.
Camera input and affine-view hashes exclude projection jitter. These observations
do not establish skeletal animation, completed rendering, combat FPS or scanout.
Optional adjacent boot_run.json supplies the observer's loss/error metadata.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import re
import sys


MAX_FILE_BYTES = 64 * 1024 * 1024
MAX_METADATA_BYTES = 2 * 1024 * 1024
MAX_ROWS = 131072
MAX_LINE_BYTES = 4096
MAX_PROBLEMS = 16
UINT64_MAX = (1 << 64) - 1
UINT32_MAX = (1 << 32) - 1
INTS = {"sample", "controls", "renders", "present_before", "view", "views",
        "mode_observed", "mode_main", "mode_sub"}
FLOATS = {"t_ms", "camera_jitter_x", "camera_jitter_y", "record_jitter_x", "record_jitter_y"}
HASHES = {"camera_input_hash", "view_hash"}
COLUMNS = INTS | FLOATS | HASHES


def unsigned(text, maximum=UINT64_MAX):
    if not re.fullmatch(r"[0-9]{1,20}", text):
        raise ValueError("invalid unsigned integer")
    value = int(text)
    if value > maximum:
        raise ValueError("unsigned integer overflow")
    return value


def parse_row(raw):
    row = {key: unsigned(raw[key], UINT32_MAX if key.startswith("mode_") or key in {"view", "views"} else UINT64_MAX)
           for key in INTS}
    for key in FLOATS:
        if len(raw[key]) > 64:
            raise ValueError("floating-point field too long")
        try:
            row[key] = float(raw[key])
        except ValueError:
            raise ValueError("invalid floating-point number") from None
        if not math.isfinite(row[key]):
            raise ValueError("non-finite number")
    for key in HASHES:
        if not re.fullmatch(r"[0-9a-fA-F]{16}", raw[key]):
            raise ValueError("invalid camera hash")
        row[key] = raw[key].lower()
    if not row["sample"] or not row["renders"] or row["t_ms"] < 0:
        raise ValueError("invalid sample/render/time range")
    if not 1 <= row["views"] <= 4 or row["view"] >= row["views"] or row["mode_observed"] > 1:
        raise ValueError("invalid view/mode range")
    return row


def bounded_rows(path):
    """Yield rows or invalid-row markers; structural/size violations fail closed."""
    if path.stat().st_size > MAX_FILE_BYTES:
        raise ValueError(f"{path.name}: exceeds {MAX_FILE_BYTES}-byte limit")
    with path.open("rb") as source:
        total = 0

        def line():
            nonlocal total
            data = source.readline(MAX_LINE_BYTES + 1)
            total += len(data)
            if len(data) > MAX_LINE_BYTES or total > MAX_FILE_BYTES:
                raise ValueError(f"{path.name}: line/file input limit exceeded")
            return data

        header = line().decode("utf-8-sig").rstrip("\r\n").split("\t")
        if len(header) != len(set(header)) or not COLUMNS.issubset(header):
            raise ValueError(f"{path.name}: missing or duplicate header columns")
        number = 0
        while data := line():
            number += 1
            if number > MAX_ROWS:
                raise ValueError(f"{path.name}: exceeds {MAX_ROWS}-row limit")
            try:
                fields = data.decode("utf-8").rstrip("\r\n").split("\t")
                if len(fields) != len(header):
                    raise ValueError("incorrect field count")
                yield number + 1, parse_row(dict(zip(header, fields))), None
            except UnicodeError:
                yield number + 1, None, "invalid UTF-8 row"
            except ValueError as error:
                yield number + 1, None, str(error)


def observer_metadata(path):
    if not path.exists():
        return {"available": False}
    try:
        if path.stat().st_size > MAX_METADATA_BYTES:
            raise ValueError("metadata input limit exceeded")
        with path.open("rb") as source:
            data = source.read(MAX_METADATA_BYTES + 1)
        if len(data) > MAX_METADATA_BYTES:
            raise ValueError("metadata input limit exceeded")
        value = json.loads(data.decode("utf-8-sig"))["camera_timing"]
        result = {"available": True}
        for key in ("samples", "overwrittenRows", "invalidSamples", "callsRejected", "ringRows"):
            item = value.get(key)
            if item is not None:
                if type(item) is not int or not 0 <= item <= UINT64_MAX:
                    raise ValueError(f"invalid observer {key}")
                result[key] = item
        for key in ("enabled", "allocationFailed", "ioFailed"):
            if key in value:
                if type(value[key]) is not bool:
                    raise ValueError(f"invalid observer {key}")
                result[key] = value[key]
        return result
    except (OSError, UnicodeError, ValueError, TypeError, KeyError, AttributeError, RecursionError) as error:
        return {"available": False, "error": str(error)}


def analyze_camera(path, metadata=None):
    path = Path(path)
    metadata = metadata if metadata is not None else observer_metadata(path.parent / "boot_run.json")
    issues, invalid_reasons = [], Counter()
    stats = Counter()
    streams, previous = {}, {}
    group, last, first = None, None, None
    pending_invalid = False

    def problem(line, reason):
        if len(issues) < MAX_PROBLEMS:
            issues.append({"line": line, "reason": reason})

    def flush():
        nonlocal group
        if group is None:
            return
        if group["invalid"] or group["duplicates"]:
            stats["excludedRenderGroups"] += 1
            stats["excludedAmbiguousRows"] += group["row_count"]
            if group["duplicates"]:
                stats["duplicateViewRows"] += group["duplicates"]
                problem(group["line"], "duplicate view in one render; entire render excluded")
            previous.clear()
            group = None
            return
        rows = group["rows"]
        if len(rows) < group["views"]:
            stats["incompleteRenderGroups"] += 1
            stats["missingViewSamples"] += group["views"] - len(rows)
        if group["barrier"]:
            previous.clear()
        for view in list(previous):
            if view not in rows:
                del previous[view]
        for view, current in sorted(rows.items()):
            stream = streams.setdefault(view, {
                "viewOrdinal": view, "samples": 0, "eligibleAdjacentIntervals": 0,
                "eligibleContinuousSegments": 0, "measuredEligibleSeconds": 0.0,
                "cameraInputHashChanges": 0, "affineViewHashChanges": 0,
                "cameraStateChangePairs": 0, "jitterChangedPairs": 0, "jitterOnlyChangePairs": 0,
                "rejectedAdjacentIntervals": Counter(), "uniqueAnimationFPS": None,
            })
            stream["samples"] += 1
            old = previous.get(view)
            if old is not None:
                reason = None
                seconds = (current["t_ms"] - old["t_ms"]) / 1000.0
                if current["renders"] != old["renders"] + 1:
                    reason = "render-id-gap"
                elif current["views"] != old["views"]:
                    reason = "view-count-changed"
                elif not old["mode_observed"] or not current["mode_observed"]:
                    reason = "mode-unobserved"
                elif (old["mode_main"], old["mode_sub"]) != (current["mode_main"], current["mode_sub"]):
                    reason = "mode-changed"
                elif seconds <= 0:
                    reason = "nonpositive-time-interval"
                if reason:
                    stream["rejectedAdjacentIntervals"][reason] += 1
                else:
                    if stream.get("_accepted_end") != old["renders"]:
                        stream["eligibleContinuousSegments"] += 1
                    stream["_accepted_end"] = current["renders"]
                    stream["eligibleAdjacentIntervals"] += 1
                    stream["measuredEligibleSeconds"] += seconds
                    input_changed = current["camera_input_hash"] != old["camera_input_hash"]
                    view_changed = current["view_hash"] != old["view_hash"]
                    jitter_changed = any(current[key] != old[key] for key in FLOATS - {"t_ms"})
                    stream["cameraInputHashChanges"] += input_changed
                    stream["affineViewHashChanges"] += view_changed
                    stream["cameraStateChangePairs"] += input_changed or view_changed
                    stream["jitterChangedPairs"] += jitter_changed
                    stream["jitterOnlyChangePairs"] += jitter_changed and not (input_changed or view_changed)
            previous[view] = current
        group = None

    for line, row, error in bounded_rows(path):
        stats["inputRows"] += 1
        if row is not None and last is not None:
            if row["sample"] <= last["sample"]:
                error = "sample order is not strictly increasing"
            elif any(row[key] < last[key] for key in ("t_ms", "renders", "controls", "present_before")):
                error = "time or cumulative counter moved backwards"
        if error:
            stats["invalidRows"] += 1
            invalid_reasons[error] += 1
            problem(line, error)
            previous.clear()
            if group is not None:
                group["invalid"] = True
            else:
                pending_invalid = True
            continue
        stats["validRows"] += 1
        if first is None:
            first = row
        gap = last is not None and row["sample"] != last["sample"] + 1
        if gap:
            stats["sampleIdGapEvents"] += 1
            stats["missingValidSampleIds"] += row["sample"] - last["sample"] - 1
        if group is not None and group["render"] != row["renders"]:
            flush()
        identity = tuple(row[key] for key in ("t_ms", "controls", "present_before", "views", "mode_observed", "mode_main", "mode_sub"))
        if group is None:
            group = {"render": row["renders"], "views": row["views"], "rows": {}, "row_count": 0,
                     "identity": identity, "line": line, "invalid": pending_invalid, "duplicates": 0, "barrier": gap}
            pending_invalid = False
        elif group["identity"] != identity:
            if not group["invalid"]:
                problem(line, "inconsistent metadata within one render; entire render excluded")
            group["invalid"] = True
        group["barrier"] |= gap
        group["row_count"] += 1
        group["duplicates"] += row["view"] in group["rows"]
        group["rows"][row["view"]] = row
        last = row
    flush()
    for stream in streams.values():
        stream.pop("_accepted_end", None)
    count_keys = ("inputRows", "validRows", "invalidRows", "excludedRenderGroups", "excludedAmbiguousRows",
                  "duplicateViewRows", "incompleteRenderGroups", "missingViewSamples", "sampleIdGapEvents", "missingValidSampleIds")
    loss = {"leadingSampleIdsAbsent": first["sample"] - 1 if first else None,
            "observerOverwrittenRows": metadata.get("overwrittenRows"),
            "observerInvalidSamples": metadata.get("invalidSamples"),
            "observerRejectedCalls": metadata.get("callsRejected"),
            "prefixMatchesReportedOverwrite": None}
    if first and "overwrittenRows" in metadata:
        loss["prefixMatchesReportedOverwrite"] = loss["leadingSampleIdsAbsent"] == metadata["overwrittenRows"]
    eligible = sum(stream["eligibleAdjacentIntervals"] for stream in streams.values())
    return {
        "schema": "fgoac.camera-timing-analysis/1", "input": str(path),
        "status": "camera-state-observation" if eligible else "no-eligible-camera-intervals",
        "counts": {key: stats[key] for key in count_keys}, "invalidRowReasons": dict(invalid_reasons),
        "firstProblems": issues, "problemDetailsCappedAt": MAX_PROBLEMS,
        "loss": loss, "observerMetadata": metadata,
        "streams": [streams[view] for view in sorted(streams)],
        "uniqueAnimationFPS": None, "uniqueAnimationFramesPerSecond": None,
        "skeletalModelKnown": False, "gpuCompletionKnown": False, "combatFpsKnown": False,
        "limitations": [
            "Camera input and affine-view hash changes exclude projection jitter; they describe camera state, not skeletal or particle animation.",
            "Comparisons use one view ordinal, consecutive render IDs, increasing time, unchanged view count and unchanged observed numeric mode.",
            "A view ordinal is not a recovered persistent camera identity. Numeric modes do not identify combat or any other scene.",
            "Invalid/ambiguous render data and sample gaps break continuity. Leading absent sample IDs may indicate ring overwrite or a truncated input; metadata distinguishes a reported overwrite.",
            "Hash equality does not establish identical animation or exclude collisions. Observations do not prove completed rendering, normal world speed or display scanout.",
        ],
        "inputLimits": {"bytesPerTsv": MAX_FILE_BYTES, "dataRows": MAX_ROWS, "bytesPerLine": MAX_LINE_BYTES,
                        "metadataBytes": MAX_METADATA_BYTES},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", type=Path)
    args = parser.parse_args()
    path = args.input / "timing-cameras.tsv" if args.input.is_dir() else args.input
    try:
        report = analyze_camera(path)
    except (OSError, UnicodeError, ValueError) as error:
        print(f"camera_timing_report: {error}", file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
