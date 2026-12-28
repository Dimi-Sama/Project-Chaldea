#!/usr/bin/env python3
"""Finds where the functions and data of one build of the game are in another build.

    build_match.py <old ago.exe> <new ago.exe> <out.json> [--addresses <file with one hex address or RVA per line>]

Needs `iced-x86` (pip). Both programs are read, never run or changed. The code is cut at the .pdata limits (and the
gaps between them); in each piece the operands that hold an address are blanked, so a piece that only moved is equal
in both builds. Pieces are aligned in order. The operands of equal pieces then say where data went: every pair is a
vote, and an address with contradicting votes is reported as such, not chosen quietly.

The output holds addresses, sizes and verdicts only: no byte of the game.
"""
import argparse
import bisect
import collections
import difflib
import hashlib
import json
import multiprocessing
import struct

BASE = 0x140000000


class Image:
    def __init__(self, path):
        d = self.d = open(path, "rb").read()
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        opt = pe + 24
        self.size = struct.unpack_from("<I", d, opt + 56)[0]
        self.stamp = struct.unpack_from("<I", d, pe + 8)[0]
        self.entry = struct.unpack_from("<I", d, opt + 16)[0]
        first = opt + struct.unpack_from("<H", d, pe + 20)[0]
        self.sections = []
        for i in range(struct.unpack_from("<H", d, pe + 6)[0]):
            at = first + 40 * i
            vs, va, rs, ro = struct.unpack_from("<IIII", d, at + 8)
            self.sections.append((d[at:at + 8].rstrip(b"\0").decode("latin1"), va, vs, ro, rs))
        text = next(s for s in self.sections if s[0] == ".text")
        self.text = (text[1], text[1] + text[2])
        pva, psz = struct.unpack_from("<II", d, opt + 112 + 24)
        po = self.offset(pva)
        cuts = {text[1], text[1] + text[2]}
        for i in range(psz // 12):
            a, b, _ = struct.unpack_from("<III", d, po + 12 * i)
            if self.text[0] <= a < b <= self.text[1]:
                cuts.update((a, b))
        cuts = sorted(cuts)
        self.pieces = list(zip(cuts, cuts[1:]))

    def offset(self, rva):
        for _, va, vs, ro, rs in self.sections:
            if va <= rva < va + min(vs, rs):
                return ro + rva - va
        return None

    def section(self, rva):
        return next((n for n, va, vs, _, _ in self.sections if va <= rva < va + vs), "?")


_image = None


def _start(path):
    global _image
    _image = Image(path)


def _digest(span):
    """[(hash, [(offset, target, kind)])] of a run of pieces."""
    import iced_x86 as x
    im, out = _image, []
    branch = {x.OpKind.NEAR_BRANCH64}
    for a, b in im.pieces[span[0]:span[1]]:
        o = im.offset(a)
        raw = im.d[o:o + b - a]
        code, refs = bytearray(raw), []
        dec = x.Decoder(64, raw, ip=a)
        for ins in dec:
            at = ins.ip - a
            c = dec.get_constant_offsets(ins)
            if ins.is_ip_rel_memory_operand:
                p = at + c.displacement_offset
                refs.append((p, ins.ip_rel_memory_address, "d"))
                code[p:p + 4] = b"\xEE" * 4
            elif c.has_displacement and c.displacement_size == 4 and 0x1000 <= ins.memory_displacement < im.size and ins.memory_displacement >= 0x100000:
                p = at + c.displacement_offset
                refs.append((p, ins.memory_displacement, "r"))
                code[p:p + 4] = b"\xEE" * 4
            if ins.op_count and ins.op_kind(0) in branch:
                t = ins.near_branch_target
                if not a <= t < b:
                    size = ins.len - c.immediate_offset if c.has_immediate else 0
                    p = at + ins.len - (size or 4)
                    refs.append((p, t, "c"))
                    code[p:at + ins.len] = b"\xEE" * (at + ins.len - p)
            elif c.has_immediate and c.immediate_size == 8:
                v = struct.unpack_from("<Q", raw, at + c.immediate_offset)[0]
                if BASE + 0x1000 <= v < BASE + im.size:
                    p = at + c.immediate_offset
                    refs.append((p, v - BASE, "i"))
                    code[p:p + 8] = b"\xEE" * 8
        out.append((hashlib.blake2b(bytes(code), digest_size=10).digest(), refs))
    return out


def steps(im, i):
    """[(rva, text without its addresses)] of the instructions of a piece."""
    import iced_x86 as x
    a, b = im.pieces[i]
    o, out = im.offset(a), []
    for ins in x.Decoder(64, im.d[o:o + b - a], ip=a):
        key = [ins.code, ins.op_count and ins.op_kind(0) == x.OpKind.NEAR_BRANCH64]
        if not key[1]:
            for k in range(ins.op_count):
                kind = ins.op_kind(k)
                if kind == x.OpKind.REGISTER:
                    key.append(ins.op_register(k))
                elif kind == x.OpKind.MEMORY:
                    d = ins.memory_displacement
                    far = ins.is_ip_rel_memory_operand or 0x100000 <= d < im.size
                    key += [ins.memory_base, ins.memory_index, ins.memory_index_scale, "@" if far else d]
                elif x.OpKind.IMMEDIATE8 <= kind <= x.OpKind.IMMEDIATE32TO64:
                    key.append(ins.immediate(k))
                else:
                    key.append(kind)
        out.append((ins.ip, tuple(key)))
    return out


def digest(path, jobs):
    im = Image(path)
    step = 2000
    spans = [(i, min(i + step, len(im.pieces))) for i in range(0, len(im.pieces), step)]
    with multiprocessing.Pool(jobs, _start, (path,)) as pool:
        parts = pool.map(_digest, spans)
    return im, [p for part in parts for p in part]


def align(a, b):
    """Index pairs of equal pieces, in order. Unique pieces first, then what touches them, then the rest."""
    pairs = {}

    def rec(a0, a1, b0, b1, depth):
        while a0 < a1 and b0 < b1 and a[a0] == b[b0]:
            pairs[a0] = b0
            a0 += 1
            b0 += 1
        while a0 < a1 and b0 < b1 and a[a1 - 1] == b[b1 - 1]:
            a1 -= 1
            b1 -= 1
            pairs[a1] = b1
        if a0 >= a1 or b0 >= b1:
            return
        ca, cb = collections.Counter(a[a0:a1]), collections.Counter(b[b0:b1])
        where = {b[j]: j for j in range(b0, b1) if cb[b[j]] == 1}
        cand = [(i, where[a[i]]) for i in range(a0, a1) if ca[a[i]] == 1 and a[i] in where]
        if not cand or depth > 60:
            if (a1 - a0) * (b1 - b0) <= 4_000_000:
                for i, j, n in difflib.SequenceMatcher(None, a[a0:a1], b[b0:b1], autojunk=False).get_matching_blocks():
                    for k in range(n):
                        pairs[a0 + i + k] = b0 + j + k
            return
        tails, back, idx = [], {}, []
        for n, (_, j) in enumerate(cand):
            k = bisect.bisect_left(tails, j)
            back[n] = idx[k - 1] if k else None
            if k == len(tails):
                tails.append(j)
                idx.append(n)
            else:
                tails[k] = j
                idx[k] = n
        chain, n = [], idx[-1]
        while n is not None:
            chain.append(cand[n])
            n = back[n]
        pa, pb = a0, b0
        for i, j in reversed(chain):
            rec(pa, i, pb, j, depth + 1)
            pairs[i] = j
            pa, pb = i + 1, j + 1
        rec(pa, a1, pb, b1, depth + 1)

    rec(0, len(a), 0, len(b), 0)
    return pairs


class Match:
    """Where the pieces of `old` are in `new`."""

    def __init__(self, old_path, new_path, jobs=8):
        self.old, da = digest(old_path, jobs)
        self.new, db = digest(new_path, jobs)
        old, new = self.old, self.new
        self.pairs = pairs = align([h for h, _ in da], [h for h, _ in db])
        self.votes = collections.defaultdict(collections.Counter)
        for i, j in pairs.items():
            for (p, t, k), (q, u, l) in zip(da[i][1], db[j][1]):
                if p == q and k == l:
                    self.votes[t][u] += 1
        self.clash = {t for t, c in self.votes.items() if len(c) > 1}
        # what is left between equal neighbours: changed, added or removed
        self.changed, self.removed, self.added = [], [], []
        ia = ib = 0
        for i, j in sorted(pairs.items()) + [(len(old.pieces), len(new.pieces))]:
            left, right = list(range(ia, i)), list(range(ib, j))
            if len(left) == len(right):
                self.changed += zip(left, right)
            else:
                self.removed += left
                self.added += right
            ia, ib = i + 1, j + 1
        self.in_place = dict(self.changed)
        self.starts = [p[0] for p in old.pieces]
        self.named = sorted(t for t in self.votes if t not in self.clash)
        self.memo = {}
        self.slots = self.pointers()

    def pointers(self):
        """Code named by pointers in data (tables of a class, lists of functions): the same place of the same table in both
        builds. {old rva: Counter of new rvas}"""
        out, old, new = collections.defaultdict(collections.Counter), self.old, self.new
        spots = [t for t in self.named if old.section(t) in (".rdata", ".data")]
        word = lambda im, a: struct.unpack_from("<Q", im.d, im.offset(a))[0] - BASE if im.offset(a) is not None and im.offset(a + 7) is not None else -1
        for lo, hi in zip(spots, spots[1:] + [0]):
            to, seen, wrong = next(iter(self.votes[lo])), [], 0
            for k in range(0, min(hi - lo, 0x4000) if hi else 8, 8):
                a, b = word(old, lo + k), word(new, to + k)
                if (old.text[0] <= a < old.text[1]) != (new.text[0] <= b < new.text[1]):
                    break                      # the tables part here
                if old.text[0] <= a < old.text[1]:
                    seen.append((a, b))
                    i = self.piece(a)
                    if i in self.pairs and old.pieces[i][1] - old.pieces[i][0] > 16:      # tiny ones look alike
                        wrong += new.pieces[self.pairs[i]][0] + a - self.starts[i] != b
            if 5 * wrong <= len(seen):         # otherwise a list that gained or lost a row
                for a, b in seen:
                    out[a][b] += 1
        return out

    def piece(self, rva):
        return bisect.bisect_right(self.starts, rva) - 1

    def inside(self, i, j):
        """Instruction starts of a changed piece -> its counterpart, where runs of instructions agree."""
        if (i, j) not in self.memo:
            ka, kb = steps(self.old, i), steps(self.new, j)
            found = {}
            for x, y, n in difflib.SequenceMatcher(None, [k for _, k in ka], [k for _, k in kb], autojunk=False).get_matching_blocks():
                if n >= 4:
                    found.update((ka[x + k][0], kb[y + k][0]) for k in range(n))
            self.memo[i, j] = found, 2 * len(found) / max(1, len(ka) + len(kb))
        return self.memo[i, j]

    def find(self, rva):
        """(new rva or None, how)"""
        old, new, votes, starts = self.old, self.new, self.votes, self.starts
        if rva in votes:
            best = votes[rva].most_common()
            return (best[0][0], "named") if len(best) == 1 else (best[0][0], "contradicting")
        if old.text[0] <= rva < old.text[1]:
            i = self.piece(rva)
            if len(self.slots.get(rva, ())) == 1 and i not in self.pairs:
                return next(iter(self.slots[rva])), "same place in a table"
            if i in self.pairs:
                return new.pieces[self.pairs[i]][0] + rva - starts[i], "equal code"
            if i in self.in_place and rva == starts[i]:
                return new.pieces[self.in_place[i]][0], "start of changed code"
            if i in self.in_place:
                at = self.inside(i, self.in_place[i])[0].get(rva)
                return at, "inside changed code" if at is None else "agreeing run in changed code"
            return None, "code not found"
        k = bisect.bisect_left(self.named, rva)
        if 0 < k < len(self.named):
            lo, hi = self.named[k - 1], self.named[k]
            dl, dh = next(iter(votes[lo])) - lo, next(iter(votes[hi])) - hi
            if dl == dh and old.section(lo) == old.section(rva) == old.section(hi):
                return rva + dl, "between two known"
        return None, "data not named"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("out")
    ap.add_argument("--addresses")
    ap.add_argument("-j", type=int, default=8)
    args = ap.parse_args()
    m = Match(args.old, args.new, args.j)
    old, new = m.old, m.new
    size = lambda im, i: im.pieces[i][1] - im.pieces[i][0]
    same = sum(size(old, i) for i in m.pairs)
    total = old.text[1] - old.text[0]
    print(f"pieces {len(old.pieces)} -> {len(new.pieces)}; equal {len(m.pairs)} ({100 * len(m.pairs) / len(old.pieces):.2f} %), "
          f"{same} of {total} bytes ({100 * same / total:.2f} %)")
    print(f"addresses named by equal code {len(m.votes)}, with contradicting votes {len(m.clash)}")
    print(f"changed in place {len(m.changed)} ({sum(size(old, i) for i, _ in m.changed)} bytes), "
          f"only old {len(m.removed)} ({sum(size(old, i) for i in m.removed)} bytes), "
          f"only new {len(m.added)} ({sum(size(new, j) for j in m.added)} bytes)")
    span = lambda im, i: [hex(BASE + im.pieces[i][0]), size(im, i)]
    result = {"old": hex(old.stamp), "new": hex(new.stamp),
              "changed": [span(old, i) + span(new, j) for i, j in m.changed],
              "only_old": [span(old, i) for i in m.removed], "only_new": [span(new, j) for j in m.added]}
    if args.addresses:
        how, table = collections.Counter(), {}
        for line in open(args.addresses):
            a = int(line.split()[0], 16)
            a += BASE if a < BASE else 0
            n, h = m.find(a - BASE)
            how[h] += 1
            table[hex(a)] = [hex(BASE + n) if n is not None else None, h, old.section(a - BASE)]
        result["addresses"] = table
        hit = sorted({m.piece(int(a, 16) - BASE) for a in table if old.text[0] <= int(a, 16) - BASE < old.text[1]} & set(m.in_place))
        result["changed_we_use"] = [span(old, i) + span(new, m.in_place[i]) + [round(m.inside(i, m.in_place[i])[1], 3)] for i in hit]
        print("changed functions we name:", len(hit))
        print("our addresses:", dict(how.most_common()))
    json.dump(result, open(args.out, "w"), indent=0)


if __name__ == "__main__":
    main()
