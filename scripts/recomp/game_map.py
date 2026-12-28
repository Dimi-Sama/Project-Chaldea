"""Reads and writes the address map of `apps/recomp-rs` (`map.rs` holds the format)."""
import zlib

MAGIC = b"FGOMAP1\n"


class Func:
    __slots__ = ("rva", "runs", "switches", "resume")

    def __init__(self, rva, runs=(), switches=(), resume=()):
        self.rva, self.runs, self.switches, self.resume = rva, list(runs), list(switches), list(resume)

    def key(self):
        return self.rva, tuple(map(tuple, self.runs)), tuple((a, tuple(t)) for a, t in self.switches), tuple(self.resume)


class Map:
    def __init__(self):
        self.sha, self.imports, self.gl, self.userops = "", (0, 0), (0, 0), []
        self.promoted, self.falls, self.repaired, self.sets = [], [], [], []

    def functions(self):
        return (f for _, chunks in self.sets for c in chunks for f in c)


def load(data):
    assert data.startswith(MAGIC)
    raw = zlib.decompress(data[len(MAGIC):], -15)
    pos = 0

    def n():
        nonlocal pos
        v = shift = 0
        while True:
            b = raw[pos]
            pos += 1
            v |= (b & 0x7F) << shift
            if b < 0x80:
                return v
            shift += 7

    def s():
        nonlocal pos
        k = n()
        pos += k
        return raw[pos - k:pos].decode()

    last = 0

    def near():
        nonlocal last
        z = n()
        last += (z >> 1) ^ -(z & 1)
        return last

    m = Map()
    m.sha = s()
    a, b, c, d = n(), n(), n(), n()
    m.imports, m.gl = (a, b), (c, d)
    m.userops = [(n(), s()) for _ in range(n())]
    m.promoted = [n() for _ in range(n())]
    m.falls = [n() for _ in range(n())]
    m.repaired = [n() for _ in range(n())]
    for _ in range(n()):
        name, chunks, last = s(), [], 0
        for _ in range(n()):
            chunk = []
            for _ in range(n()):
                f = Func(near())
                f.runs = [(near(), n()) for _ in range(n())]
                f.switches = [(near(), [near() for _ in range(n())]) for _ in range(n())]
                f.resume = [near() for _ in range(n())]
                chunk.append(f)
            chunks.append(chunk)
        m.sets.append((name, chunks))
    assert pos == len(raw)
    return m


def save(m):
    out, last = bytearray(), 0

    def n(v):
        while v >= 0x80:
            out.append(v & 0x7F | 0x80)
            v >>= 7
        out.append(v)

    def s(t):
        n(len(t.encode()))
        out.extend(t.encode())

    def near(v):
        nonlocal last
        d = v - last
        n((d << 1) ^ (d >> 63))
        last = v

    s(m.sha)
    for v in (*m.imports, *m.gl):
        n(v)
    n(len(m.userops))
    for i, t in m.userops:
        n(i)
        s(t)
    for l in (m.promoted, m.falls, m.repaired):
        n(len(l))
        for v in l:
            n(v)
    n(len(m.sets))
    for name, chunks in m.sets:
        s(name)
        n(len(chunks))
        last = 0
        for chunk in chunks:
            n(len(chunk))
            for f in chunk:
                near(f.rva)
                n(len(f.runs))
                for a, c in f.runs:
                    near(a)
                    n(c)
                n(len(f.switches))
                for a, t in f.switches:
                    near(a)
                    n(len(t))
                    for v in t:
                        near(v)
                n(len(f.resume))
                for v in f.resume:
                    near(v)
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    return MAGIC + z.compress(bytes(out)) + z.flush()
