#!/usr/bin/env python3
"""Writes one valid frame per message type into fuzz/corpus/ as fuzzer seeds.

Encoded here with struct, independently of the C++ codec, straight from the
spec's field tables. Byte 0 of each seed is the fuzz target's chunk-size byte.

Usage: python3 fuzz/make_seeds.py
"""

import pathlib
import struct

VERSION = 1


def frame(msg_type: int, body: bytes) -> bytes:
    return struct.pack("<HBB", len(body), msg_type, VERSION) + body


def sym(s: str) -> bytes:
    return s.encode("ascii").ljust(12, b"\0")


SEEDS = {
    "quote": frame(1, sym("SYNTH4") + struct.pack("<QIqIq", 1, 100, 342000, 200, 342100)),
    "trade": frame(2, sym("SYNTH4") + struct.pack("<QIqcq", 2, 50, 342050, b"B", 7)),
    "heartbeat": frame(3, struct.pack("<Q", 3)),
    "session_control": frame(4, struct.pack("<QB", 4, 1)),
    "new_order": frame(10, struct.pack("<Q", 1) + sym("SYNTH4")
                       + struct.pack("<cQqcIq", b"A", 5, 7, b"B", 50, 342050)),
    "exec_report": frame(11, struct.pack("<QQBIqB", 1, 6, 1, 50, 342050, 0)),
}

if __name__ == "__main__":
    out = pathlib.Path(__file__).parent / "corpus"
    out.mkdir(exist_ok=True)
    everything = b""
    for name, data in SEEDS.items():
        (out / f"seed_{name}").write_bytes(b"\x07" + data)
        everything += data
    (out / "seed_all").write_bytes(b"\x07" + everything)
    print(f"wrote {len(SEEDS) + 1} seeds to {out}")
