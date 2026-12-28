"""The three small tables of names and addresses the runtime is built with, read from the game's program.

  game_tables.py <ago.exe> <gl first slot> <gl end> <output directory>

imports_table.h       each import slot and the function the program expects there
gl_slots.h            each place the program keeps an OpenGL function's address in, and its name
boot_image_profile.h  the class tables and throw descriptions of the C++ library's exceptions, and the thread storage template

They hold no code of the game. Needs capstone.
"""
import os
import re
import struct
import sys

import capstone

BASE = 0x140000000


class Image:
    def __init__(self, path):
        raw = open(path, "rb").read()
        pe = struct.unpack_from("<I", raw, 0x3C)[0]
        count, size = struct.unpack_from("<H", raw, pe + 6)[0], struct.unpack_from("<H", raw, pe + 20)[0]
        self.dirs = [struct.unpack_from("<II", raw, pe + 24 + 112 + 8 * i) for i in range(16)]
        self.data = bytearray(struct.unpack_from("<I", raw, pe + 24 + 56)[0])
        self.sections = {}
        for i in range(count):
            at = pe + 24 + size + 40 * i
            vsize, rva, rsize, off = struct.unpack_from("<IIII", raw, at + 8)
            self.data[rva:rva + rsize] = raw[off:off + rsize]
            self.sections[raw[at:at + 8].rstrip(b"\0").decode()] = (rva, vsize)

    def u32(self, at):
        return struct.unpack_from("<I", self.data, at)[0]

    def u64(self, at):
        return struct.unpack_from("<Q", self.data, at)[0]

    def text(self, at):
        return bytes(self.data[at:self.data.index(0, at)]).decode("latin-1")


def imports(im):
    out, at = [], im.dirs[1][0]
    while im.u32(at + 12):
        names, module, slot = im.u32(at) or im.u32(at + 16), im.text(im.u32(at + 12)), im.u32(at + 16)
        while v := im.u64(names):
            out.append((slot, module, "#%d" % (v & 0xFFFF) if v >> 63 else im.text(v + 2)))
            names, slot = names + 8, slot + 8
        at += 20
    return sorted(out)


def exceptions(im):
    """name -> (class table, throw description)"""
    rdata, size = im.sections[".rdata"]
    end = rdata + size
    names = {m[1].decode(): m.start() - 16 for m in re.finditer(rb"\.\?AV(\w+)@std@@\0", bytes(im.data))}
    words = struct.unpack_from("<%dI" % (size // 4), im.data, rdata)
    wanted = {v: k for k, v in names.items()}
    where = {}
    for i, w in enumerate(words):
        if w in wanted:
            where.setdefault(wanted[w], []).append(rdata + 4 * i)
    pointers = {}
    for at in range(rdata, end - 7, 8):
        pointers.setdefault(im.u64(at) - BASE, []).append(at)
    places = {}
    for i, w in enumerate(words):
        if rdata <= w < end:
            places.setdefault(w, []).append(rdata + 4 * i)
    out = {}
    for name in ("length_error", "out_of_range", "bad_alloc", "invalid_argument", "exception"):
        table = thrown = None
        for at in where.get(name, []):
            # complete object locator: signature 1, offset 0, its own address at +20
            if im.u32(at - 12) == 1 and im.u32(at - 8) == 0 and im.u32(at + 8) == at - 12:
                found = [p + 8 for p in pointers.get(at - 12, [])]
                assert len(found) == 1, (name, found)
                table = found[0]
            # catchable type: its description is the first of the list a throw description names at +12
            for lst in places.get(at - 4, []):
                if 1 <= im.u32(lst - 4) <= 8:
                    for ti in places.get(lst - 4, []):
                        if im.u32(ti - 12) == 0 and im.sections[".text"][0] <= im.u32(ti - 8) < rdata:
                            thrown = min(ti - 12, thrown or ti)
        out[name] = (table, thrown)
    return out


def gl(im, first, end):
    """name -> slot: `lea rcx, name; call; mov [slot], rax`, the way the program fills them"""
    text, size = im.sections[".text"]
    code, out = bytes(im.data[text:text + size]), {}
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    for m in re.finditer(rb"\x48\x89\x05", code):
        at = text + m.start()
        slot = at + 7 + struct.unpack_from("<i", im.data, at + 3)[0]
        if not first <= slot < end:
            continue
        name = None
        for back in range(5, 48):
            if im.data[at - back:at - back + 3] == b"\x48\x8d\x0d":
                s = at - back + 7 + struct.unpack_from("<i", im.data, at - back + 3)[0]
                if 0 < s < len(im.data) and re.match(rb"w?gl[A-Z]\w+\0", bytes(im.data[s:s + 80])):
                    name = im.text(s)
                    between = [i.mnemonic for i in md.disasm(bytes(im.data[at - back:at]), at - back)]
                    assert "call" in between, (hex(at), between)
                    break
        if name:
            assert out.setdefault(slot, name) == name, (hex(slot), name)
    return sorted(out.items())


def main():
    exe, first, end, out = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16), sys.argv[4]
    im = Image(exe)
    os.makedirs(out, exist_ok=True)

    def write(name, lines):
        open(os.path.join(out, name), "w", newline="\n").write("".join(l + "\n" for l in lines))
        print(name, len(lines))

    write("imports_table.h", ['IMP(0x%x, "%s", "%s")' % (s, m, n.replace("\\", "\\\\").replace('"', '\\"')) for s, m, n in imports(im)])
    write("gl_slots.h", ['BOOT_GL_SLOT(0x%xu, "%s")' % x for x in gl(im, first, end)])
    lines = []
    for name, (table, thrown) in exceptions(im).items():
        lines += ["#define VFT_STD_%s 0x%xu" % (name.upper(), table)] if table else []
        lines += ["#define TI_STD_%s 0x%xu" % (name.upper(), thrown)] if thrown and name != "exception" else []
    tls = im.dirs[9][0]
    lines += ["#define TLS_RAW_BEGIN 0x%xULL" % im.u64(tls), "#define TLS_RAW_END 0x%xULL" % im.u64(tls + 8),
              "#define TLS_INDEX_VA 0x%xULL" % im.u64(tls + 16), "#define TLS_ZERO_FILL %uu" % im.u32(tls + 32)]
    write("boot_image_profile.h", lines)


main()
