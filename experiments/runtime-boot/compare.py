"""Validate owned runtime boot reports and every captured RGBA pixel."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path


def validate(root: Path, backend: str) -> dict:
    report = json.loads((root / "state/boot.json").read_text(encoding="utf-8"))
    expected_fields = {
        "reportStage": "after-stop-before-report-write-and-destroy",
        "scope": "owned synthetic boot", "backend": backend, "status": 0,
        "steps": 3, "frames": 3, "captures": 3, "gpuExecuted": True,
        "submitted": 3, "completed": 3, "coreShutdowns": 1,
        "serviceEvents": [1, 11, 2, 12, 100, 101, 22, 21],
        "serviceOrderVerified": True, "externalLauncherUsed": False,
        "originalGameExecuted": False,
    }
    for key, value in expected_fields.items():
        if report.get(key) != value:
            raise ValueError(f"{backend}: boot report {key}={report.get(key)!r}, expected {value!r}")
    frames = []
    for frame in range(1, 4):
        path = root / f"cache/frames/frame-{frame:02}.rgba"
        data = path.read_bytes()
        if len(data) != 64 * 64 * 4:
            raise ValueError(f"{backend}: frame {frame} byte count {len(data)}")
        color = [0, 0, 0, 255]
        color[frame - 1] = 255
        for y in range(64):
            for x in range(64):
                pixel = bytes(color if 16 <= x < 48 and 16 <= y < 48 else [0, 0, 0, 255])
                offset = (y * 64 + x) * 4
                if data[offset:offset+4] != pixel:
                    raise ValueError(f"{backend}: frame {frame} pixel ({x},{y}) {data[offset:offset+4]!r}, expected {pixel!r}")
        frames.append({"frame": frame, "pixels": 4096, "sha256": hashlib.sha256(data).hexdigest()})
    return {"backend": backend, "boot": report, "frames": frames, "oraclePixels": 12288}


def compare(gl: Path, vk: Path) -> dict:
    results = [validate(gl, "gl"), validate(vk, "vk")]
    for frame in range(1, 4):
        relative = f"cache/frames/frame-{frame:02}.rgba"
        if (gl / relative).read_bytes() != (vk / relative).read_bytes():
            raise ValueError(f"cross-backend mismatch in frame {frame}")
    translated = all(result["boot"].get("translatedSubsystemExecuted") is True for result in results)
    r3 = all((root / "state/guest-teardown.json").exists() for root in (gl, vk))
    profiles = [json.loads((root / "state/guest-teardown.json").read_text())["profileVersion"] for root in (gl, vk)] if r3 else []
    r4 = profiles == [4, 4]
    return {"schemaVersion": 1, "scope": "owned renderer continuation after R4" if translated and r4 else "owned renderer continuation after R3" if translated and r3 else "owned renderer continuation after R2" if translated else "owned synthetic boot only", "passed": True,
            "translatedSubsystemExecuted": translated,
            "originalGameExecuted": False, "externalLauncherUsed": False,
            "crossBackendMismatchedPixels": 0, "backends": results}


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("gl", type=Path)
    parser.add_argument("vk", type=Path)
    args = parser.parse_args()
    print(json.dumps(compare(args.gl, args.vk), indent=2))
