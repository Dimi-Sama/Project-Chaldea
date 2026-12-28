#!/usr/bin/env python3
"""Rewrites the addresses of the game in our own source files for another build.

    carry_source.py <old ago.exe> <old map> <new ago.exe> <entries.json> [--decided decided.txt] [--apply] <files...>

Certain: a function entry or an instruction the map knows, or data that equal code names. `decided.txt` settles the others,
one per line: `<old> <new>` or `<old> number` (not an address). Without --apply only the undecided ones are listed.
"""
import argparse
import collections
import json
import sys
import re

import build_match
import flow
import game_map

NUMBER = re.compile(r"(?<![0-9A-Za-z_])(0[xX])([0-9a-fA-F]{4,9}|[0-9a-f]{1,4}(?:_[0-9a-f]{4}){1,3})(?=(?:[uU]?[lL]{0,2}|_?u32|_?u64|_?usize)(?![0-9A-Za-z_]))|(?<![0-9A-Za-z])f_([0-9a-f]{4,7})(?![0-9A-Za-z_])")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser()
    ap.add_argument("old"), ap.add_argument("map"), ap.add_argument("new"), ap.add_argument("entries")
    ap.add_argument("files", nargs="+")
    ap.add_argument("--decided")
    ap.add_argument("--apply", action="store_true")
    ap.add_argument("--grouped", action="store_true", help="only the numbers written in groups, 0x88_3920")
    args = ap.parse_args()
    m = build_match.Match(args.old, args.new)
    was = game_map.load(open(args.map, "rb").read())
    entries = {int(a, 16): int(b, 16) for a, b in json.load(open(args.entries)).items()}
    known = {f.rva for f in was.functions()}
    fl, spots = flow.Flow(m.old, set()), set()
    decided = {}
    if args.decided:
        for line in open(args.decided, encoding="utf-8"):
            line = line.split("#")[0].split()
            if line:
                decided[int(line[0], 16)] = None if line[1] == "number" else int(line[1], 16)
    runs = sorted((a, n) for f in was.functions() for a, n in f.runs)
    import bisect
    firsts = [a for a, _ in runs]

    def instruction(rva):
        k = bisect.bisect_right(firsts, rva) - 1
        while k >= 0 and runs[k][0] > rva - 0x8000:
            at, n = runs[k]
            for _ in range(n):
                if at >= rva:
                    break
                at += fl.at(at).len
            if at == rva:
                return True
            if at > rva:
                return False
            k -= 1
        return False

    memo = {}

    def carry(v):
        """(new, why) or (None, why); why starts with '?' when a person has to look"""
        if v in decided:
            return decided[v], "decided"
        if v < 0x10000 or v >= m.old.size:
            return None, "outside"
        where = m.old.section(v)
        slot = m.slots.get(v, {})
        if v in entries:
            if slot and entries[v] not in slot:
                return None, f"?would be 0x{entries[v]:x}, but its table names " + " ".join(f"0x{t:x}" for t in slot)
            return entries[v], "function"
        if v in known and m.find(v)[1] == "same place in a table":
            return m.find(v)[0], "function by its table"
        if v in known:
            return None, "?function that is gone"
        if where == ".text":
            to, how = m.find(v)
            if not instruction(v):
                return None, "?no instruction there"
            return (to, "instruction") if to is not None and how in ("named", "equal code", "agreeing run in changed code", "same place in a table") else (None, "?" + how)
        to, how = m.find(v)
        if how == "named":
            return to, "data"
        return None, f"?{how}" + (f", would be 0x{to:x}" if to is not None else "")

    open_, doubt, count = {}, {}, collections.Counter()
    for path in args.files:
        raw = open(path, "rb").read().decode("utf-8")
        code = re.sub(r"/\*.*?\*/|//[^\n]*", lambda c: " " * len(c[0]), raw, flags=re.S)

        def swap(c):
            text = c[2] or c[3]
            grouped = "_" in text                    # Rust: 0x88_3920
            if args.grouped and not grouped:
                return c[0]
            text = text.replace("_", "")
            v = int(text, 16)
            absolute = v >= build_match.BASE
            rva = v - build_match.BASE if absolute else v
            if rva not in memo:
                memo[rva] = carry(rva)
            to, why = memo[rva]
            comment = code[c.start()] == " "
            if why.startswith("?"):
                line = raw[raw.rfind("\n", 0, c.start()) + 1:raw.find("\n", c.start())].strip()
                if not comment or rva >= 0x100000:
                    open_.setdefault(rva, [why, m.old.section(rva), []])[2].append(("comment " if comment else "") + path.split("/")[-1] + ": " + line[:150])
                return c[0]
            if to is None:
                return c[0]
            count[why] += 1
            if not comment and v not in decided and (rva < 0x100000 or not rva & 0xFFF or why == "instruction"):
                doubt.setdefault(rva, [why, to, []])[2].append(path.split("/")[-1] + ": " + raw[raw.rfind("\n", 0, c.start()) + 1:raw.find("\n", c.start())].strip()[max(0, c.start() - raw.rfind("\n", 0, c.start()) - 90):][:150])
            if not comment and rva < 0x10000:
                line = raw[raw.rfind("\n", 0, c.start()) + 1:raw.find("\n", c.start())].strip()
                open_.setdefault(rva, ["?small number that is also a " + why, "", []])[2].append(path.split("/")[-1] + ": " + line[:150])
                if rva not in decided:
                    return c[0]
            new = f"{to + (build_match.BASE if absolute else 0):x}"
            new = new.upper() if text.upper() == text and text.lower() != text else new
            new = new.rjust(len(text), "0")
            if grouped:
                new = re.sub(r"(?<=.)(?=(?:.{4})+$)", "_", new)
            return (c[1] or "f_") + new

        out = NUMBER.sub(swap, raw)
        if args.apply and out != raw:
            open(path, "wb").write(out.encode("utf-8"))
    print("moved", dict(count), "| open", len(open_), collections.Counter(v[0].split(",")[0] for v in open_.values()))
    for v in sorted(open_):
        why, where, lines = open_[v]
        if v in decided:
            continue
        lines.sort(key=lambda l: l.startswith("comment"))
        print(f"0x{v:x} {where} {why} x{len(lines)} | {lines[0]}")

    print("-- moved, worth a look: small or round numbers, and places inside functions")
    for v in sorted(doubt):
        print(f"0x{v:x} -> 0x{doubt[v][1]:x} {doubt[v][0]} x{len(doubt[v][2])} | {doubt[v][2][0]}")


if __name__ == "__main__":
    main()
