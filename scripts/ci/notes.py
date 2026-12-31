"""The notes of a beta, from its part of CHANGELOG.md: notes.py <0.1.2-beta.1>"""
import re, sys
from pathlib import Path

version = sys.argv[1]
base = version.split("-")[0]
text = Path(__file__).resolve().parents[2].joinpath("CHANGELOG.md").read_text("utf-8")
part = re.search(rf"^## {re.escape(base)} .*?\n(.*?)(?=^## |\Z)", text, re.M | re.S)
if not part or not part[1].strip():
    sys.exit(f"CHANGELOG.md says nothing about {base}")
print(f"""**A beta: newer, and less tried than [the stable version](https://github.com/Dimi-Sama/Project-Chaldea/releases/latest).** The launcher gets it by itself with
Settings > Language and more > Launcher updates > Beta. Saves and settings stay.

{part[1].strip()}

Windows: the zip. Linux and Steam Deck: the AppImage. The PS5 kit comes with the stable versions.
**There is no game in these files**: you need your own copy, version 11.51.""")
