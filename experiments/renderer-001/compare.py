"""Check both captures against an analytic synthetic oracle, then each other.

Run GPU executables separately after explicit approval. This script only reads
owned PPM files. Failure is nonzero even when both backends produce the same bug.
"""
import argparse
import hashlib
import json
from pathlib import Path

def load(path):
    raw = Path(path).read_bytes()
    magic, dimensions, maximum, pixels = raw.split(b"\n", 3)
    assert (magic, dimensions, maximum) == (b"P6", b"128 128", b"255"), "unexpected capture format"
    assert len(pixels) == 128 * 128 * 3, "truncated capture"
    return pixels

def expected(x, y):
    if not (16 <= x < 112 and 16 <= y < 112):
        return bytes((0, 0, 0))
    # Capture top first. UV increases upwards; source row0 has red/green.
    return bytes(((0,0,255),(255,255,255),(255,0,0),(0,255,0))[(y >= 64)*2 + (x >= 64)])

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("gl"); parser.add_argument("vk", nargs="?")
    parser.add_argument("--single-backend", choices=("gl", "vk"), help="Validate one real capture without implying a cross-backend comparison")
    args=parser.parse_args()
    if bool(args.single_backend) == bool(args.vk):
        parser.error("provide two captures, or one capture with --single-backend")
    gl = load(args.gl)
    vk = load(args.vk) if args.vk else None
    captures = (("gl",gl),("vk",vk)) if vk is not None else ((args.single_backend,gl),)
    report={"schema":2,"workload":"indexed-textured-quad-128x128", "pixels":16384,
            "comparison":"cross-backend" if vk is not None else "single-backend-oracle"}
    ok=True
    for name,data in captures:
        bad=sum(data[(y*128+x)*3:(y*128+x)*3+3] != expected(x,y) for y in range(128) for x in range(128))
        report[name]={"sha256":hashlib.sha256(data).hexdigest(),"oracle_mismatch_pixels":bad}
        ok &= bad == 0
    if vk is not None:
        report["backend_mismatch_pixels"]=sum(gl[i:i+3]!=vk[i:i+3] for i in range(0,len(gl),3))
        ok &= report["backend_mismatch_pixels"] == 0
    report["passed"]=bool(ok)
    print(json.dumps(report,indent=2)); return 0 if ok else 1

if __name__ == "__main__": raise SystemExit(main())
