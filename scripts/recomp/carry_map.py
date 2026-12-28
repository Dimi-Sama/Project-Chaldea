#!/usr/bin/env python3
"""Makes the address map of a new build of the game from the map of another one.

    carry_map.py <old ago.exe> <old map> <new ago.exe> <new map> [<entries.json: old function -> new function>]

A function whose code is equal in both builds (build_match.py) is moved. The others, and the functions only the new build
has, are followed in the new program (flow.py, which finds 131386 of the 131418 functions of 11.00 exactly as their checked
map has them, and the others with more code, not less). Anything not understood is printed: none of it is guessed.
"""
import collections
import hashlib
import json
import struct
import sys

import iced_x86 as x

import build_match
import flow
import game_map


def code(im, a, n):
    """[rva] of n instructions from a, and the end"""
    o, out = im.offset(a), []
    for i in x.Decoder(64, im.d[o:o + 15 * n], ip=a):
        out.append(i.ip)
        if len(out) == n:
            return out, i.ip + i.len
    return out, None


def inner(im, fl, m):
    """Entries that begin in the middle of an instruction of another function: a sign of a wrong entry."""
    length = {}
    for f in m.functions():
        for a, n in f.runs:
            for at in code(im, a, n)[0]:
                length[at] = f.rva
    middle = {at + k for at in length for k in range(1, fl.at(at).len)} if len(fl.known) > 0 else set()
    return sorted(f.rva for f in m.functions() if f.rva in middle)


def main():
    old_path, old_map, new_path, out_path = sys.argv[1:5]
    entries_path = sys.argv[5] if len(sys.argv) > 5 else None
    m = build_match.Match(old_path, new_path)
    old, new = m.old, m.new
    was = game_map.load(open(old_map, "rb").read())
    ends, goes = flow.no_return(old, was)
    never = {t for t in ends if ends[t] > goes[t]}

    def move(rva):
        i = m.piece(rva)
        return new.pieces[m.pairs[i]][0] + rva - m.starts[i] if i in m.pairs else None

    def must(rva, what):
        n, how = m.find(rva)
        if n is None or how == "contradicting":
            sys.exit(f"{what} 0x{rva:x}: {how}")
        return n

    carried, again, lost, guesses = {}, {}, [], collections.Counter()
    for f in was.functions():
        spots, ok = [], True
        for a, n in f.runs:
            for at in code(old, a, n)[0]:
                to = move(at)
                if to is None:
                    ok = False
                    break
                spots.append(to)
            if not ok:
                break
        targets = [t for _, l in f.switches for t in l] + f.resume
        if ok and all(move(t) is not None for t in targets):
            g = game_map.Func(move(f.rva))
            here = None
            for at in spots:                     # equal instructions have equal lengths, so runs stay runs unless a piece moved
                if at == here:
                    g.runs[-1][1] += 1
                else:
                    g.runs.append([at, 1])
                o = new.offset(at)
                here = at + x.Decoder(64, new.d[o:o + 15], ip=at).decode().len
            g.runs = [tuple(r) for r in g.runs]
            g.switches = [(move(a), [move(t) for t in l]) for a, l in f.switches]
            g.resume = [move(t) for t in f.resume]
            carried[f.rva] = g
        else:
            n, how = m.find(f.rva)
            if how != "named" and len(m.slots.get(f.rva, ())) == 1:
                n, how = next(iter(m.slots[f.rva])), "same place in a table"
            if how == "start of changed code":       # after the padding, where functions begin
                while new.d[new.offset(n)] == 0xCC:
                    n += 1
                if n % 16 and old.d[old.offset(f.rva) - 1] == 0xCC and new.d[new.offset(n) - 1] != 0xCC:
                    n, how = None, "start of changed code, but not of a function"
            guesses[how] += 1
            if n is None or how == "contradicting":
                lost.append((f.rva, how))
            else:
                again[f.rva] = n

    entries = {g.rva for g in carried.values()} | set(again.values())
    result = game_map.Map()
    result.sha = hashlib.sha256(new.d).hexdigest()
    result.imports = tuple(must(was.imports[0], "imports") + k for k in (0, was.imports[1] - was.imports[0]))
    result.gl = (must(was.gl[0], "gl"), must(was.gl[1] - 8, "gl") + 8)
    if result.gl[1] - result.gl[0] != was.gl[1] - was.gl[0]:
        sys.exit("the OpenGL table has another size")
    result.userops = was.userops
    fl = flow.Flow(new, entries, {must(t, "no return") for t in never}, result.imports, result.gl, must(flow.SETJMP, "setjmp"))
    resumes = fl.resumes()

    covered = set()
    for g in carried.values():
        for a, n in g.runs:
            covered.update(code(new, a, n)[0])
    fresh, notes = {}, []

    def follow(rva):
        got, sw, odd, res = fl.follow(rva)
        g = game_map.Func(rva, flow.runs(got), [], res)
        for site, t in sw:
            g.switches.append((site, list(dict.fromkeys(t))))
        fresh[rva] = g
        covered.update(got)
        notes.extend((rva, a, w) for a, w in odd)
        seen = set()
        for a in got:
            i = fl.at(a)
            if i.flow_control in (flow.F.CALL, flow.F.UNCONDITIONAL_BRANCH, flow.F.CONDITIONAL_BRANCH):
                if i.near_branch_target not in got:
                    seen.add(i.near_branch_target)
                elif i.flow_control == flow.F.CALL:
                    seen.add(i.near_branch_target)
        return seen

    todo = sorted(again.values())
    why = collections.Counter()
    begins = {a for a, _, u in fl.frames() if not u & 1 and not new.d[new.offset(u)] >> 3 & 4}

    # frames the checked map leaves out too: code nothing reaches
    known = {f.rva for f in was.functions()}
    dead = {move(a) for a, _, _ in flow.Flow(old, set()).frames() if a not in known}

    def add(found, reason):
        for t in sorted(found):
            if t not in entries:
                entries.add(t)
                todo.append(t)
                why[reason] += 1

    while True:
        while todo:
            add(follow(todo.pop()), "called")
        leas, words = set(), set()
        for g in fresh.values():
            for a, n in g.runs:
                for at in code(new, a, n)[0]:
                    i = fl.at(at)
                    if i.mnemonic == x.Mnemonic.LEA and i.is_ip_rel_memory_operand and new.text[0] <= i.ip_rel_memory_address < new.text[1]:
                        leas.add(i.ip_rel_memory_address)
        stops = {t for v in resumes.values() for t in v if isinstance(v, set)}
        add({t for t in leas if t not in covered and t not in stops}, "address taken")
        for name, va, vs, ro, rs in new.sections:
            if name in (".rdata", ".data", "_RDATA"):
                for k in range(0, min(vs, rs) - 7, 8):
                    v = struct.unpack_from("<Q", new.d, ro + k)[0] - build_match.BASE
                    if new.text[0] <= v < new.text[1] and v not in covered:
                        words.add(v)
        add({w for w in words if not any(w - k in covered and w - k + fl.at(w - k).len > w for k in range(1, 15))}, "pointer in data")
        if not todo:
            add({t for a, l in fl.owned.items() if a in covered for t in l if t not in covered}, "catch or clean-up")
        if not todo:
            add({a for a in begins if a not in covered and a not in dead}, "frame nobody names")
        if not todo:
            break

    # a carried function that jumps to code which is an entry now is still right: the translator decides by its own instructions
    by_rva = {**{g.rva: g for g in carried.values()}, **fresh}
    placed = set()
    for name, chunks in was.sets:
        layout = []
        for chunk in chunks:
            row = []
            for f in chunk:
                rva = carried[f.rva].rva if f.rva in carried else again.get(f.rva)
                if rva is not None and rva in by_rva and rva not in placed:
                    placed.add(rva)
                    row.append(by_rva[rva])
            layout.append(row)
        result.sets.append((name, layout))
    rest = [by_rva[r] for r in sorted(by_rva.keys() - placed)]
    if rest:
        result.sets.append(("added", [rest[i:i + 500] for i in range(0, len(rest), 500)]))
    result.falls = sorted({must(t, "falls") for t in was.falls} | {a for r, a, w in notes if w == "runs into the next function"})
    result.repaired = [must(t, "repaired") for t in was.repaired]
    result.promoted = [must(t, "promoted") for t in was.promoted]
    open(out_path, "wb").write(game_map.save(result))
    if entries_path:
        json.dump({f"{a:x}": f"{b:x}" for a, b in [*((a, g.rva) for a, g in carried.items()), *again.items()]}, open(entries_path, "w"))

    print(f"functions {sum(1 for _ in was.functions())} -> {sum(1 for _ in result.functions())}: moved {len(carried)}, followed again "
          f"{len(again)}, new {dict(why)}, not found any more {len(lost)}")
    print("falls", [hex(v) for v in result.falls[:20]], "repaired", [hex(v) for v in result.repaired], "imports", [hex(v) for v in result.imports], "gl", [hex(v) for v in result.gl])
    print("found again by", dict(guesses))
    print("entries inside another function's instructions:", [hex(v) for v in inner(new, fl, result)[:20]])
    odd = lambda im, l: [v for v in l if v % 16 and im.d[im.offset(v) - 1] not in (0xCC, 0xC3, 0x90)]
    print("entries without padding before them: old", len(odd(old, [f.rva for f in was.functions()])), "new", len(odd(new, [f.rva for f in result.functions()])),
          "of the found ones", [hex(v) for v in odd(new, again.values())][:20], "old side", len(odd(old, again)))
    print("not understood", len(notes))
    for r, a, w in notes[:60]:
        print(f"  0x{r:x} at 0x{a:x}: {w}")
    left = sorted(begins - covered - dead)
    print("frames left out", len(begins - covered), "of them not left out in the old map", [hex(v) for v in left[:20]])
    print("lost", [(hex(a), h) for a, h in lost[:60]])


if __name__ == "__main__":
    main()
