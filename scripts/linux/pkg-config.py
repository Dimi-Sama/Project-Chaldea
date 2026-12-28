#!/usr/bin/env python3
"""Minimal pkg-config for cross-compiling against the pinned Linux sysroot on a host without pkg-config.

Reads the sysroot's .pc files (usr/lib/x86_64-linux-gnu/pkgconfig, usr/lib/pkgconfig, usr/share/pkgconfig) and
answers the queries CMake's FindPkgConfig makes: --version, --exists, --modversion, --variable=, --cflags[-only-I|
-only-other], --libs[-only-L|-only-l|-only-other], --print-errors, --short-errors, --static. Include and library
directories are prefixed with the sysroot, as pkg-config does with PKG_CONFIG_SYSROOT_DIR. Module arguments may carry
version constraints ("wayland-client >= 1.18" or "wayland-client>=1.18").

The sysroot is FGO_LINUX_SYSROOT, else PKG_CONFIG_SYSROOT_DIR, else build/deps/linux-sysroot-bullseye-amd64.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SYSROOT = os.environ.get('FGO_LINUX_SYSROOT') or os.environ.get('PKG_CONFIG_SYSROOT_DIR') or \
    os.path.normpath(os.path.join(HERE, '..', '..', 'build', 'deps', 'linux-sysroot-bullseye-amd64'))
SYSROOT = SYSROOT.replace('\\', '/')
DIRS = [SYSROOT + d for d in ('/usr/lib/x86_64-linux-gnu/pkgconfig', '/usr/lib/pkgconfig', '/usr/share/pkgconfig')]


def find_pc(name):
    for d in DIRS:
        p = os.path.join(d, name + '.pc')
        if os.path.isfile(p):
            return p
    return None


def parse(name, cache={}):
    if name in cache:
        return cache[name]
    path = find_pc(name)
    if not path:
        cache[name] = None
        return None
    variables, fields = {'pcfiledir': os.path.dirname(path).replace('\\', '/')}, {}

    def expand(v):
        for _ in range(16):
            n = re.sub(r'\$\{(\w+)\}', lambda m: variables.get(m.group(1), ''), v)
            if n == v:
                break
            v = n
        return v
    with open(path, encoding='utf-8', errors='replace') as f:
        for raw in f:
            line = raw.split('#', 1)[0].strip()
            if not line:
                continue
            m = re.match(r'^([A-Za-z0-9_.]+)\s*=\s*(.*)$', line)
            if m:
                variables[m.group(1)] = expand(m.group(2).strip())
                continue
            m = re.match(r'^([A-Za-z0-9_.]+)\s*:\s*(.*)$', line)
            if m:
                fields[m.group(1)] = expand(m.group(2).strip())
    cache[name] = (variables, fields)
    return cache[name]


def vkey(v):
    return [int(x) if x.isdigit() else x for x in re.split(r'[.\-+~]', v) if x]


def satisfies(have, op, want):
    a, b = vkey(have), vkey(want)
    try:
        c = (a > b) - (a < b)
    except TypeError:
        c = (have > want) - (have < want)
    return {'>=': c >= 0, '<=': c <= 0, '=': c == 0, '>': c > 0, '<': c < 0, '!=': c != 0}[op]


def split_modules(args):
    """'a >= 1.0 b' / 'a>=1.0,b' -> [(name, op, version)]"""
    text = ' '.join(args).replace(',', ' ')
    text = re.sub(r'\s*(>=|<=|!=|=|<|>)\s*', r' \1 ', text)
    toks, out, i = text.split(), [], 0
    while i < len(toks):
        name, op, ver = toks[i], None, None
        if i + 2 < len(toks) + 0 and i + 1 < len(toks) and toks[i + 1] in ('>=', '<=', '!=', '=', '<', '>'):
            op, ver = toks[i + 1], toks[i + 2] if i + 2 < len(toks) else ''
            i += 3
        else:
            i += 1
        out.append((name, op, ver))
    return out


def requires(fields, static):
    names = []
    for key in ('Requires',) + (('Requires.private',) if static else ()):
        for name, _, _ in split_modules([fields.get(key, '')]):
            names.append(name)
    return names


def closure(names, static, private_for_cflags=False):
    seen, order = set(), []

    def visit(n):
        if n in seen:
            return
        seen.add(n)
        pc = parse(n)
        if not pc:
            return
        order.append(n)
        for r in requires(pc[1], static or private_for_cflags):
            visit(r)
    for n in names:
        visit(n)
    return order


def sysrooted(flag):
    for p in ('-I', '-L'):
        if flag.startswith(p) and flag[2:].startswith('/') and not flag[2:].startswith(SYSROOT):
            return p + SYSROOT + flag[2:]
    if flag.startswith('-isystem/'):
        return '-isystem' + SYSROOT + flag[8:]
    return flag


def main(argv):
    opts, mods = [], []
    for a in argv:
        (opts if a.startswith('--') else mods).append(a)
    static = '--static' in opts
    if '--version' in opts:
        print('0.29.2')
        return 0
    if '--atleast-pkgconfig-version' in ' '.join(opts):
        return 0
    specs = split_modules(mods)
    missing = []
    for name, op, ver in specs:
        pc = parse(name)
        if not pc:
            missing.append("Package '%s' not found" % name)
        elif op and not satisfies(pc[1].get('Version', '0'), op, ver):
            missing.append("Requested '%s %s %s' but version of %s is %s" % (name, op, ver, name, pc[1].get('Version', '0')))
    if missing:
        if '--print-errors' in opts or '--short-errors' in opts:
            sys.stderr.write('\n'.join(missing) + '\n')
        return 1
    if '--exists' in opts and len(opts) <= 4 and not any(o.startswith(('--cflags', '--libs', '--modversion', '--variable')) for o in opts):
        return 0
    names = [n for n, _, _ in specs]
    out = []
    for o in opts:
        if o == '--modversion':
            for n in names:
                print(parse(n)[1].get('Version', ''))
            return 0
        if o.startswith('--variable='):
            var = o.split('=', 1)[1]
            v = parse(names[0])[0].get(var, '')
            if var in ('prefix', 'libdir', 'includedir', 'pkgdatadir', 'datadir', 'sysconfdir') and v.startswith('/'):
                v = SYSROOT + v
            print(v)
            return 0
    want_cflags = [o for o in opts if o.startswith('--cflags')]
    want_libs = [o for o in opts if o.startswith('--libs')]
    if want_cflags:
        flags = []
        for n in closure(names, static, private_for_cflags=True):
            flags += parse(n)[1].get('Cflags', '').split()
        flags = [sysrooted(f) for f in flags]
        kind = want_cflags[0]
        if kind == '--cflags-only-I':
            flags = [f for f in flags if f.startswith('-I')]
        elif kind == '--cflags-only-other':
            flags = [f for f in flags if not f.startswith('-I')]
        out += flags
    if want_libs:
        flags = []
        for n in closure(names, static):
            flags += parse(n)[1].get('Libs', '').split()
            if static:
                flags += parse(n)[1].get('Libs.private', '').split()
        flags = [sysrooted(f) for f in flags]
        kind = want_libs[0]
        if kind == '--libs-only-L':
            flags = [f for f in flags if f.startswith('-L')]
        elif kind == '--libs-only-l':
            flags = [f for f in flags if f.startswith('-l')]
        elif kind == '--libs-only-other':
            flags = [f for f in flags if not f.startswith(('-L', '-l'))]
        out += flags
    dedup = []
    for f in out:
        if f not in dedup:
            dedup.append(f)
    # CMake splits the answer with Unix shell rules: a flag holding a space (the checkout path) is quoted whole
    def quoted(f):
        if ' ' not in f:
            return f
        for prefix in ('-isystem', '-I', '-L'):
            if f.startswith(prefix):  # CMake strips the prefix before splitting: quote the path only
                return prefix + '"' + f[len(prefix):] + '"'
        return '"' + f + '"'
    print(' '.join(quoted(f) for f in dedup))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
