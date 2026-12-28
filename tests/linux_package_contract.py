"""Inspect an existing Linux archive without executing/extracting its contents."""
import hashlib
import json
from pathlib import PurePosixPath
import sys
import tarfile


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: python tests/linux_package_contract.py ARCHIVE.tar.gz")
    with tarfile.open(sys.argv[1], "r:gz") as archive:
        members = archive.getmembers()
        roots = {PurePosixPath(m.name).parts[0] for m in members}
        assert len(roots) == 1
        root = roots.pop()
        files = {}
        for member in members:
            path = PurePosixPath(member.name)
            assert not path.is_absolute() and ".." not in path.parts
            assert member.isdir() or member.isfile(), f"unexpected link/special member: {path}"
            assert member.uid == member.gid == 0
            if member.isfile():
                relative = str(path.relative_to(root))
                assert path.suffix.lower() not in {".exe", ".farc", ".fgs", ".local", ".bmp"}
                assert not any(p in {"state", "cache", "profiles", "backups", "scratch"} for p in path.parts)
                data = archive.extractfile(member).read()
                files[relative] = data
                executable = relative.endswith(".sh") or (relative.startswith("bin/") and not relative.endswith(".conf")) or relative.endswith("_tests") \
                    or relative in {"share/recomp/clang", "share/recomp/mold", "Project Chaldea.desktop"}
                assert member.mode == (0o755 if executable else 0o644), (relative, oct(member.mode))
                if relative.endswith(".sh"):
                    assert data.startswith(b"#!/bin/sh\n") and b"\r" not in data
        scripts = {"fgo-play.sh", "fgo-selftest.sh", "fgo-diagnostics.sh", "fgo-check.sh", "check-vulkan-features.sh"}
        scripts.update({"fgo-install-launcher.sh", "fgo-steamdeck.sh", "bin/start-launcher.sh"})
        # the launcher and what it recompiles the player's game with; never the translated game itself
        for name in ("bin/fgo-launcher-rs", "share/recomp/clang", "share/recomp/mold"):
            assert files[name].startswith(b"\x7fELF"), name
        assert {"share/recomp/libclang_rt.builtins.a", "share/licenses/LLVM.txt", "share/licenses/mold.txt",
                "share/licenses/unrar.txt", "share/licenses/Ghidra-SLEIGH.txt"} <= files.keys()
        assert len(files["bin/fgo-arcade-portable"]) < 40_000_000, "the runner has the translated game linked in"
        assert not any("fgo-game" in name for name in files)
        assert {name for name in files if name.endswith(".sh")} == scripts
        assert len([name for name in files if name.startswith("tests/") and name.endswith("_tests")]) == 35
        assert {"tests/host_save_tests", "tests/profile_store_tests", "tests/data/guest_crt_golden.txt",
                "tests/display_mode_tests", "tests/startup_contract_tests", "tests/win32_memory_tests", "tests/boot_display_tests",
                "bin/fgo-arcade-portable", "bin/fgo-profiles", "README-LINUX.md"} <= files.keys()
        if any(name.startswith("share/fsr1/") for name in files):
            pins = {
                "ffx_a.h": "f60e2722fcd13989523b9164d776ab382b3692791767f3bf8bb19967f763f3fb",
                "ffx_fsr1.h": "93c3922362ea7fc99cbcc698ca30c98de4f8c246d1fbb0b09e015ddef38ce3a5",
                "license.txt": "db089274ce766da70f5b7d791029c3486f9f9e27c8c79c652689603d3192e802",
            }
            for name, digest in pins.items():
                assert hashlib.sha256(files["share/fsr1/" + name]).hexdigest() == digest
            pin = json.loads(files["share/fsr1/fgo-pin.json"])
            assert pin["name"] == "FidelityFX-FSR" and pin["license"] == "MIT"
            assert pin["commit"] == "a21ffb8f6c13233ba336352bdff293894c706575"
        hashes = {}
        for line in files["MANIFEST.txt"].decode("utf-8").splitlines():
            if len(line) > 66 and all(c in "0123456789abcdef" for c in line[:64]):
                name = line[66:]
                if name.startswith("./"):
                    name = name[2:]
                hashes[name] = line[:64]
        assert hashes.keys() == files.keys() - {"MANIFEST.txt"}
        for name, digest in hashes.items():
            assert hashlib.sha256(files[name]).hexdigest() == digest, name
    print(f"Archive contract passed: {len(files)} files, 35 test programs, {len(scripts)} LF scripts, explicit modes, all hashes verified")


if __name__ == "__main__":
    main()
