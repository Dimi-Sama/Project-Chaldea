"""Follows the code of one function of the game: its instructions, its jump tables, where it continues after a catch.

Used by carry_map.py for the functions that differ between two builds. `python flow.py <ago.exe> <map>` follows every
function of a build whose map is known and compares: that is how far this file can be trusted.
"""
import collections
import multiprocessing
import struct
import sys

import iced_x86 as x

import build_match
import game_map

F = x.FlowControl
R = x.Register
# how many rows an index check allows beyond its limit
LIMITS = {x.Mnemonic.JA: 1, x.Mnemonic.JBE: 1, x.Mnemonic.JAE: 0, x.Mnemonic.JB: 0}

SETJMP = 0x116B362      # of 11.00, for the check below


def callee(i):
    if i.flow_control == F.CALL:
        return i.near_branch_target
    return i.ip_rel_memory_address if i.flow_control == F.INDIRECT_CALL and i.is_ip_rel_memory_operand else None


class Flow:
    def __init__(self, image, entries, noreturn=(), imports=(0, 0), gl=(0, 0), setjmp=None):
        self.im, self.entries, self.noreturn = image, entries, noreturn
        self.slots = imports, gl
        self.known, self.setjmp = {}, setjmp
        self.unwind = None

    def at(self, rva):
        i = self.known.get(rva)
        if i is None:
            o = self.im.offset(rva)
            if o is None:
                return None
            i = x.Decoder(64, self.im.d[o:o + 15], ip=rva).decode()
            self.known[rva] = i
        return i

    def ends(self, i):
        """A call that never returns: of a function, or of an import (by its slot)."""
        return callee(i) in self.noreturn

    def u32(self, rva):
        o = self.im.offset(rva)
        return struct.unpack_from("<I", self.im.d, o)[0] if o is not None else None

    def table(self, site, order):
        """Targets of an indirect jump, row by row, or None. The shape is the compiler's: index check, base of the image,
        optional byte table, table of RVAs, add, jump. A jump through memory is a virtual call at the end of a function, also when
        the function has a table before it."""
        if self.at(site).op_kind(0) != x.OpKind.REGISTER:
            return None
        load = byte = None
        todo, seen = [(site, None, None, None, 0)], set()
        while todo:                                    # backwards over every way that leads here
            at, load, byte, limit, depth = todo.pop(0)
            for prev in order.get(at, ()):
                if (prev, limit) in seen or depth > 40:
                    continue
                seen.add((prev, limit))
                i, l, y, m = self.at(prev), load, byte, limit
                disp = i.memory_displacement if any(i.op_kind(k) == x.OpKind.MEMORY for k in range(i.op_count)) else 0
                inside = self.im.text[0] <= disp < self.im.text[1] and not i.is_ip_rel_memory_operand
                if l is None:
                    if i.mnemonic == x.Mnemonic.MOV and inside and i.memory_index_scale == 4:
                        l = i
                elif y is None and i.mnemonic == x.Mnemonic.MOVZX and inside:
                    y = i
                elif i.mnemonic in LIMITS:
                    m = LIMITS[i.mnemonic]
                elif i.mnemonic == x.Mnemonic.CMP and m is not None:
                    n = self.value(i, prev, order)
                    if n is not None and n + m <= 4096:
                        rows = range(n + m)
                        if y is not None:
                            o = self.im.offset(y.memory_displacement)
                            rows = self.im.d[o:o + n + m]
                        return [self.u32(l.memory_displacement + 4 * r) for r in rows]
                    continue
                todo.append((prev, l, y, m, depth + 1))
        return None

    def value(self, cmp, at, order):
        """The limit of an index check: a constant, or a register that was set to one just before."""
        if x.OpKind.IMMEDIATE8 <= cmp.op_kind(1) <= x.OpKind.IMMEDIATE32TO64:
            return cmp.immediate(1)
        if cmp.op_kind(1) != x.OpKind.REGISTER:
            return None
        want = x.RegisterExt.full_register(cmp.op_register(1))
        for _ in range(60):
            if len(order.get(at, ())) != 1:
                return None
            at = next(iter(order[at]))
            i = self.at(at)
            if i.op_count and i.op_kind(0) == x.OpKind.REGISTER and x.RegisterExt.full_register(i.op0_register) == want:
                return i.immediate(1) if i.mnemonic == x.Mnemonic.MOV and i.op_kind(1) != x.OpKind.REGISTER and x.OpKind.IMMEDIATE8 <= i.op_kind(1) <= x.OpKind.IMMEDIATE32TO64 else None
        return None

    def follow(self, entry):
        """(instructions {rva: length}, [(site, targets)], [(site, why)] not understood)"""
        got, switches, odd, order, jumps = {}, [], [], {}, []
        todo = [entry]
        while True:
            while todo:
                at = todo.pop()
                prev = None
                while True:
                    if prev is not None:
                        order.setdefault(at, set()).add(prev)
                    if at in got:
                        break
                    i = self.at(at)
                    if i is None or i.is_invalid:
                        odd.append((at, "not an instruction"))
                        break
                    got[at] = i.len
                    nxt, fc = at + i.len, i.flow_control
                    if fc in (F.RETURN, F.EXCEPTION):
                        break
                    if fc == F.INTERRUPT:
                        if i.mnemonic == x.Mnemonic.INT3 or i.mnemonic == x.Mnemonic.INT:
                            break
                    if fc == F.UNCONDITIONAL_BRANCH:
                        t = i.near_branch_target
                        if t in got or t == entry or t not in self.entries:
                            order.setdefault(t, set()).add(at)
                            todo.append(t)
                        break
                    if fc == F.CONDITIONAL_BRANCH:
                        t = i.near_branch_target
                        if t == entry or t not in self.entries:
                            order.setdefault(t, set()).add(at)
                            todo.append(t)
                    elif fc == F.INDIRECT_BRANCH:
                        if i.is_ip_rel_memory_operand and any(a <= i.ip_rel_memory_address < b for a, b in self.slots):
                            break
                        jumps.append(at)
                        break
                    elif self.ends(i):
                        break
                    if nxt in self.entries and nxt != entry:
                        odd.append((at, "runs into the next function"))
                        break
                    prev, at = at, nxt
            # an index check is only found once every way to the jump is known
            for at in jumps:
                t = self.table(at, order)
                if t is not None:
                    switches.append((at, t))
                    for v in t:
                        order.setdefault(v, set()).add(at)
                    todo.extend(v for v in t if v not in got)
            left = [at for at in jumps if at not in {a for a, _ in switches}]
            jumps = left
            todo.extend(t for t in self.catches(got) if t not in got)
            if not todo:
                break
        odd += [(at, "indirect jump") for at in jumps]
        return got, sorted(switches), odd, sorted(self.catches(got))

    # -- C++ exceptions -------------------------------------------------------------------------------------------------
    def frames(self):
        """[(begin, end, unwind info)] of .pdata"""
        im = self.im
        pe = struct.unpack_from("<I", im.d, 0x3C)[0]
        va, size = struct.unpack_from("<II", im.d, pe + 24 + 112 + 24)
        o = im.offset(va)
        return [struct.unpack_from("<III", im.d, o + 12 * k) for k in range(size // 12)]

    def resumes(self):
        """{begin of a frame: addresses where its function continues after a catch}, read from the handlers' data"""
        im, out, funclets, self.owned = self.im, {}, set(), {}
        for a, b, u in self.frames():
            o = im.offset(u)
            if o is None or u & 1:
                continue
            first, _, codes, _ = im.d[o:o + 4]
            if first >> 3 & 4 or not first >> 3 & 1:       # chained, or no exception handler
                continue
            h = o + 4 + 2 * (codes + (codes & 1))
            info = struct.unpack_from("<I", im.d, h + 4)[0]
            i = im.offset(info)
            if i is None or i + 28 > len(im.d) or struct.unpack_from("<I", im.d, i)[0] & 0x1FFFFFFF not in (0x19930520, 0x19930521, 0x19930522):
                continue
            states, unwinds, blocks, where = struct.unpack_from("<IIII", im.d, i + 4)
            y = im.offset(unwinds) if states else None
            mine = self.owned.setdefault(a, set())         # {begin of a frame: its catches and clean-ups}
            mine.update(struct.unpack_from("<I", im.d, y + 8 * k + 4)[0] for k in range(states if y is not None else 0))
            t = im.offset(where) if blocks else None
            for k in range(blocks if t is not None else 0):
                count, handlers = struct.unpack_from("<iI", im.d, t + 20 * k + 12)
                y = im.offset(handlers)
                for c in range(count if y is not None else 0):
                    funclet = struct.unpack_from("<I", im.d, y + 20 * c + 12)[0]
                    mine.add(funclet)
                    out.setdefault(info, set()).update(self.continuations(funclet))
                    out.setdefault(("frame", a), set()).add(info)
            mine.discard(0)
            funclets |= mine
        self.funclets = funclets
        # the pieces a catch or a clean-up runs share the data of their function; they do not continue there themselves
        return {k: v for k, v in out.items() if not (isinstance(k, tuple) and k[1] in funclets)}

    def continuations(self, funclet):
        found, todo, seen = set(), [funclet], set()
        while todo:
            at, rax = todo.pop(), None
            while at not in seen:
                seen.add(at)
                i = self.at(at)
                if i is None or i.is_invalid:
                    break
                if i.mnemonic == x.Mnemonic.LEA and i.op0_register == R.RAX and i.is_ip_rel_memory_operand:
                    rax = i.ip_rel_memory_address
                elif i.flow_control == F.RETURN:
                    if rax is not None:
                        found.add(rax)
                    break
                elif self.ends(i):
                    break
                elif i.flow_control in (F.CONDITIONAL_BRANCH, F.UNCONDITIONAL_BRANCH):
                    if i.near_branch_target not in self.entries:
                        todo.append(i.near_branch_target)
                    if i.flow_control == F.UNCONDITIONAL_BRANCH:
                        break
                elif i.flow_control in (F.INDIRECT_BRANCH, F.INTERRUPT, F.EXCEPTION):
                    break
                at += i.len
        return found

    def catches(self, got):
        if self.unwind is None:
            r = self.resumes()
            self.unwind = {k[1]: set().union(*(r[i] for i in v)) for k, v in r.items() if isinstance(k, tuple)}
        out = {t for a in self.unwind.keys() & got.keys() for t in self.unwind[a]}
        if self.setjmp is not None:
            out |= {a + n for a, n in got.items() if callee(self.at(a)) == self.setjmp}
        return out


def runs(got):
    out = []
    end = None
    for a in sorted(got):
        if a == end:
            out[-1][1] += 1
        else:
            out.append([a, 1])
        end = a + got[a]
    return [tuple(r) for r in out]


def no_return(image, m):
    """Functions after whose call the checked map never continues."""
    ends, goes = collections.Counter(), collections.Counter()
    flow = Flow(image, set())
    for f in m.functions():
        for a, n in f.runs:
            o = image.offset(a)
            for k, i in enumerate(x.Decoder(64, image.d[o:o + 15 * n], ip=a)):
                if k == n:
                    break
                if callee(i) is not None:
                    (ends if k == n - 1 else goes)[callee(i)] += 1
    return ends, goes


_f = _m = None


def _start(path, map_path, never):
    global _f, _m
    im = build_match.Image(path)
    m = game_map.load(open(map_path, "rb").read())
    _m = list(m.functions())
    _f = Flow(im, {f.rva for f in _m}, never, m.imports, m.gl, SETJMP)


def _check(span):
    bad, same = [], 0
    for f in _m[span[0]:span[1]]:
        got, sw, odd, res = _f.follow(f.rva)
        mine = runs(got)
        what = [n for n, a, b in (("runs", mine, sorted(f.runs)), ("switch", [(a, sorted(set(t))) for a, t in sw], sorted((a, sorted(set(t))) for a, t in f.switches)), ("resume", res, sorted(f.resume))) if a != b]
        if what:
            bad.append((f.rva, what, odd, sum(n for _, n in f.runs), len(got), sorted(set(f.runs) ^ set(mine))[:4]))
        else:
            same += 1
    return same, bad


if __name__ == "__main__":
    im = build_match.Image(sys.argv[1])
    m = game_map.load(open(sys.argv[2], "rb").read())
    ends, goes = no_return(im, m)
    never = {t for t in ends if ends[t] > goes[t]}
    print("never return", len(never), "| mixed", [(hex(t), ends[t], goes[t]) for t in ends if goes[t]][:20])
    total = sum(1 for _ in m.functions())
    with multiprocessing.Pool(10, _start, (sys.argv[1], sys.argv[2], never)) as p:
        parts = p.map(_check, [(i, min(i + 1500, total)) for i in range(0, total, 1500)])
    bad = [b for _, l in parts for b in l]
    print("identical", sum(s for s, _ in parts), "different", len(bad), collections.Counter("+".join(b[1]) for b in bad))
    for b in bad:
        print(hex(b[0]), b[1], [(hex(a), w) for a, w in b[2]][:3], b[3], b[4], [(hex(a), n) for a, n in b[5]])
