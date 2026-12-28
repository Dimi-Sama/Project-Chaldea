#!/usr/bin/env python3
"""Gives the functions of an optimisation profile their addresses in another build of the game.

    llvm-profdata merge --text old.profdata -o old.txt
    carry_profile.py old.txt entries.json new.txt        entries.json comes from carry_map.py
    llvm-profdata merge new.txt -o new.profdata
"""
import collections
import json
import re
import sys

entries, count = json.load(open(sys.argv[2])), collections.Counter()


def name(m):
    to = entries.get(m[1])
    count["moved" if to else "gone"] += 1
    return f"f_{to or 'gone_' + m[1]}{m[2] or ''}"


with open(sys.argv[1]) as text, open(sys.argv[3], "w", newline="\n") as out:
    for line in text:
        out.write(re.sub(r"^f_([0-9a-f]+)(:\d+)?$", name, line))
print(dict(count))
