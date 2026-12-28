#!/usr/bin/env python3
"""What changed in a function between two builds, addresses set aside.

    compare_functions.py <old ago.exe> <new ago.exe> <entries.json> [--all] [-C n] <old rva>...

Prints a diff of the instructions: every address the two builds name differently but that means the same thing is
written the same way, so what is left is a real change (another offset in a class, another constant, more code).
"""
import argparse
import difflib
import json
import re
import sys

import iced_x86 as x

import build_match
import flow


def text(fl, entry, name):
    fm = x.Formatter(x.FormatterSyntax.INTEL)
    got = fl.follow(entry)[0]
    order = sorted(got)
    place = {a: k for k, a in enumerate(order)}
    out = []
    for a in order:
        i = fl.at(a)
        s = fm.format(i)
        if i.is_ip_rel_memory_operand:
            t = i.ip_rel_memory_address
            s = re.sub(r"\[[0-9A-F]+h\]", f"[{name(t)}]", s)
        elif i.flow_control in (flow.F.CALL, flow.F.CONDITIONAL_BRANCH, flow.F.UNCONDITIONAL_BRANCH) and i.op0_kind in (
                x.OpKind.NEAR_BRANCH64, x.OpKind.NEAR_BRANCH32):
            t = i.near_branch_target
            s = s.split(" ")[0] + (" here" if t in place else f" {name(t)}")
        elif i.memory_index != x.Register.NONE and i.memory_displacement > 0x1000 and i.memory_displacement < 0x3000000:
            # a table reached from the start of the program: a jump table inside the function, or data
            d = i.memory_displacement
            s = re.sub(r"[0-9A-F]{4,}h", lambda k: name(d) if d >= 0x1200000 else "table", s)
        out.append((a, s))
    return out


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser()
    ap.add_argument("old"), ap.add_argument("new"), ap.add_argument("entries")
    ap.add_argument("rva", nargs="+")
    ap.add_argument("-C", type=int, default=2)
    ap.add_argument("--short", action="store_true", help="only the number of changed instructions")
    args = ap.parse_args()
    m = build_match.Match(args.old, args.new)
    entries = {int(a, 16): int(b, 16) for a, b in json.load(open(args.entries)).items()}
    back = {}
    for a, b in entries.items():
        back.setdefault(b, a)

    def old_name(t):
        n = entries.get(t) or m.find(t)[0]
        return f"@{n:x}" if n else f"old:{t:x}"

    fo, fn = flow.Flow(m.old, set(entries)), flow.Flow(m.new, set(entries.values()))
    for r in args.rva:
        r = int(r, 16)
        if r not in entries:
            print(f"== 0x{r:x}: not in the new build")
            continue
        a, b = text(fo, r, old_name), text(fn, entries[r], lambda t: f"@{t:x}")
        s = difflib.SequenceMatcher(None, [t for _, t in a], [t for _, t in b], autojunk=False)
        blocks = [g for g in s.get_opcodes() if g[0] != "equal"]
        print(f"== 0x{r:x} -> 0x{entries[r]:x}: {len(a)} -> {len(b)} instructions, {sum(g[2] - g[1] for g in blocks)} gone, {sum(g[4] - g[3] for g in blocks)} new")
        if args.short:
            continue
        for group in s.get_grouped_opcodes(args.C):
            print("  ...")
            for tag, i1, i2, j1, j2 in group:
                if tag == "equal":
                    for k in range(i2 - i1):
                        print(f"    {a[i1 + k][0]:x}/{b[j1 + k][0]:x} {a[i1 + k][1]}")
                else:
                    for k in range(i1, i2):
                        print(f"  - {a[k][0]:x} {a[k][1]}")
                    for k in range(j1, j2):
                        print(f"  + {b[k][0]:x} {b[k][1]}")


if __name__ == "__main__":
    main()
