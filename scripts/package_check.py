#!/usr/bin/env python3
"""What both packages need besides their files.

  package_check.py licenses <cargo registry src> <out file> <Cargo.lock> ...   the licence texts of the Rust crates
  package_check.py paths <package directory>                                   refuses programs that name this computer's directories
"""
import re, sys
from pathlib import Path


def licenses(registry: Path, out: Path, locks: list[Path]) -> None:
    crates = set()
    for lock in locks:
        for block in lock.read_text("utf-8").split("[[package]]")[1:]:
            if 'source = "registry' in block:
                crates.add(tuple(re.search(rf'^{key} = "(.*)"', block, re.M)[1] for key in ("name", "version")))
    texts, without = {}, []
    for name, version in sorted(crates):
        found = next((d for d in registry.glob(f"*/{name}-{version}") if d.is_dir()), None)
        if not found: # a crate for another system: Cargo did not fetch it, and it is not in the program
            continue
        files = sorted(f for f in found.iterdir() if f.is_file() and re.match(r"(LICEN[CS]E|COPYING|NOTICE|UNLICENSE)", f.name, re.I))
        kind = re.search(r'^license = "(.*)"', (found / "Cargo.toml").read_text("utf-8"), re.M)
        if not files:
            without.append(f"{name} {version}: {kind[1] if kind else 'see its page on crates.io'}")
        for f in files:
            texts.setdefault(f.read_text("utf-8", "replace").strip(), []).append(f"{name} {version}")
    with out.open("w", encoding="utf-8", newline="\n") as o:
        o.write("The programs contain code of these Rust crates (https://crates.io), under the licences below.\n")
        for text, users in texts.items():
            o.write(f"\n{'=' * 100}\n{', '.join(dict.fromkeys(users))}\n{'-' * 100}\n{text}\n")
        o.write(f"\n{'=' * 100}\nWithout a text of their own:\n" + "".join(f"  {w}\n" for w in without))
    print(f"licences: {len(crates)} crates, {len(texts)} texts")


def paths(package: Path) -> None:
    here = {str(p) for p in (Path.home(), Path(__file__).resolve().parents[1])}
    words = {v.encode(c) for p in here for v in (p, p.replace("\\", "/"), re.sub(r"^(\w):", lambda m: "/" + m[1].lower(), p.replace("\\", "/"))) for c in ("utf-8", "utf-16-le")}
    wrong = [str(f.relative_to(package)) for f in sorted(package.rglob("*")) if f.is_file() and any(w in f.read_bytes() for w in words)]
    if wrong:
        sys.exit("refused: these name a directory of this computer: " + ", ".join(wrong))
    print("paths: none of this computer's")


if __name__ == "__main__":
    if len(sys.argv) > 4 and sys.argv[1] == "licenses":
        licenses(Path(sys.argv[2]), Path(sys.argv[3]), [Path(p) for p in sys.argv[4:]])
    elif len(sys.argv) == 3 and sys.argv[1] == "paths":
        paths(Path(sys.argv[2]))
    else:
        sys.exit(__doc__)
