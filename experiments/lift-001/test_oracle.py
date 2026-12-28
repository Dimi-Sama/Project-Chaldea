"""Deterministic owned-code differential test against Python's zlib oracle.

This never loads or executes ago.exe or any extracted original bytes.
Run: python test_oracle.py --probe /absolute/path/to/lift001_probe
"""

import argparse
import random
import subprocess
import zlib


def run(probe, cases, contract_expected=None):
    lines = []
    expected = []
    for seed, data in cases:
        if isinstance(data, int):
            lines.append(f"null:{seed:08x}:{data}")
            expected.append(1)
        else:
            lines.append(f"{seed:08x}:{data.hex()}")
            expected.append(zlib.adler32(data, seed) & 0xFFFFFFFF)
    if contract_expected is not None:
        expected = contract_expected
    result = subprocess.run(
        [probe], input="\n".join(lines) + "\n", text=True,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True, timeout=60,
    )
    observed = [int(line, 16) for line in result.stdout.splitlines()]
    if len(observed) != len(expected):
        raise AssertionError(f"received {len(observed)} results for {len(expected)} cases")
    for index, (actual, oracle) in enumerate(zip(observed, expected)):
        if actual != oracle:
            seed, data = cases[index]
            length = data if isinstance(data, int) else len(data)
            raise AssertionError(
                f"case {index}, seed={seed:08x}, length={length}: "
                f"owned={actual:08x}, expected={oracle:08x}"
            )
    return observed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True)
    arguments = parser.parse_args()
    rng = random.Random(0x10BDC70)
    lengths = (0, 1, 2, 14, 15, 16, 17, 31, 32, 5551, 5552, 5553,
               5554, 11103, 11104, 11105, 1048576)
    # Both halves must be below 65521 for independent zlib acceptance.
    # Python zlib's empty-input wrapper preserves noncanonical seeds,
    # whereas the supplied original's short-input branch normalizes them.
    seeds = (0, 1, 0xFFF0FFF0, 0x12345678)
    cases = []
    for length in lengths:
        payloads = (bytes(length), bytes([255]) * length, rng.randbytes(length))
        for payload in payloads:
            for seed in seeds:
                cases.append((seed, payload))
    for _ in range(100):
        seed = (rng.randrange(65521) << 16) | rng.randrange(65521)
        cases.append((seed, rng.randbytes(rng.randrange(20000))))
    run(arguments.probe, cases)

    # These are hand-derived from the visible original's arithmetic; they
    # test the documented static contract, not an independent original run.
    static_vectors = (
        (0xFFF1FFF1, b"", 0x00000000),
        (0xFFFFFFFF, b"", 0x000E000E),
        (0xFFF1FFF1, b"\0", 0x00000000),
        (0xFFFFFFFF, b"\0", 0x001C000E),
        (0xFFFFFFFF, b"\xff", 0x011B010D),
        (0xFFFFFFF0, b"\0", 0xFFFEFFF0),
        (0xFFFFFFF0, b"\x01", 0x000E0000),
        (0xFFF1FFF1, b"\0\0", 0x00000000),
        (0xFFF1FFF1, b"\xff\xff", 0x02FD01FE),
        (0xFFFFFFFF, b"\0\0", 0x002A000E),
        (0xFFFFFFFF, b"\xff\xff", 0x0327020C),
        (0xFFFFFFFF, bytes(16), 0x00EE000E),
        (0xFFF1FFF1, bytes(5552), 0x00000000),
        (0xFFFFFFFF, bytes(5552), 0x2FBD000E),
        (0xFFFFFFFF, bytes(5553), 0x2FCB000E),
    )
    run(arguments.probe, [(seed, data) for seed, data, _ in static_vectors],
        [expected for _, _, expected in static_vectors])
    null_cases = []
    for seed in seeds + (0xFFF1FFF1, 0xFFFFFFFF):
        for length in (0, 2, 15, 16, 5552, 0xFFFFFFFF):
            null_cases.append((seed, length))
    run(arguments.probe, null_cases)

    # Each chain seed comes from the previously observed native result.
    # Include empty chunks and cross the implementation's modulo boundaries.
    payload = rng.randbytes(20000)
    position, observed_seed, chain_calls = 0, 1, 0
    for length in (0, 1, 15, 16, 5551, 5552, 5553, 3312, 0):
        chunk = payload[position:position + length]
        observed_seed = run(arguments.probe, [(observed_seed, chunk)])[0]
        position += len(chunk)
        chain_calls += 1
    assert position == len(payload)
    assert observed_seed == zlib.adler32(payload)
    modeled = subprocess.run(
        [arguments.probe], input="null:00000001:1\nnull:ffffffff:1\n"
        "null:00000000:0\n00000001:00\n", text=True,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10,
    )
    assert modeled.returncode == 0
    assert modeled.stdout.splitlines() == ["would-fault", "would-fault",
                                           "00000001", "00010001"]
    print(f"PASS: {len(cases)} canonical-seed zlib oracle cases, "
          f"{chain_calls} chained calls, {len(static_vectors)} noncanonical "
          f"static-contract vectors, {len(null_cases)} null-reset cases; "
          f"2 null/length-1 cases safely modeled; Python zlib runtime "
          f"{zlib.ZLIB_RUNTIME_VERSION}. Original differential: unverified.")


if __name__ == "__main__":
    main()
