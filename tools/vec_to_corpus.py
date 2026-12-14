#!/usr/bin/env python3
"""Turns the conformance vectors into a seed corpus for fuzz/fuzz_rx.c: one file per vector case, in the input
format of the target (knobs byte, then each frame prefixed by its u16 LE length). The device cases also go through
the connection: as they are ("conn_"), and after the handshake of a vector, with the connection READY ("ready_"). The
objects of the role order go to the orders' mode (0x81, "order_"): the object, two of operation, a connection and its
HELLO_ACK, a reboot, and the object again; and once more with the first byte of each signature 0x5A, which the
target's verify takes as good (order_signed_), so the accepted orders, their waits and trials are reached.
Usage: python3 tools/vec_to_corpus.py tests/vectors/devui-1.vec <out dir>
"""

import os
import sys


def moved_id(frame):
    """The frame with its id (u32 LE after type, flags and session) two ahead; shorter than a header, as it is."""
    if len(frame) < 8:
        return frame
    i = (int.from_bytes(frame[4:8], "little") + 2) & 0xFFFFFFFF
    return frame[:4] + i.to_bytes(4, "little") + frame[8:]


def main():
    vec, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    cases, cur = [], None
    for line in open(vec, encoding="utf-8"):
        w = line.strip().split(" ", 1)
        if w[0] == "case":
            cur = {"name": w[1], "role": "", "frames": [], "phase": "", "sessions": 0, "order": b""}
        elif cur is None:
            continue
        elif w[0] == "role":
            cur["role"] = w[1]
        elif w[0] == "order":
            cur["order"] = bytes.fromhex(w[1].replace(" ", ""))
        elif w[0] == "phase":
            cur["phase"] = w[1]
        elif w[0] == "session":
            cur["sessions"] += 1
        elif w[0] == "recv":
            h = w[1].replace(" ", "") if len(w) > 1 and w[1] != "-" else ""
            cur["frames"].append(bytes.fromhex(h))
        elif w[0] == "end":
            cases.append(cur)
            cur = None
    # A connection only handles GOAWAY, PARAMS, ERROR and the sessions once READY: the CHALLENGE and HELLO_ACK of this
    # case open it, for the "ready_" seeds below (F1 T0.8: without them, 5 minutes never reached those handlers).
    hs = next(c for c in cases if c["name"] == "device/handshake/challenge-then-ack")["frames"][:2]
    n = 0
    for c in cases:
        if c["role"] == "order" and c["order"]:
            frames = [c["order"], b"\xff", b"\xff", b"\x00\x00\x00", b"", c["order"]]
            data = bytes([0x81]) + b"".join(len(f).to_bytes(2, "little") + f for f in frames)
            with open(os.path.join(out, "order_" + c["name"].replace("/", "_")), "wb") as f:
                f.write(data)
            o = bytearray(c["order"])
            if len(o) >= 7:
                signed = 6 + int.from_bytes(o[4:6], "little")
                for i in range(o[signed] if signed < len(o) else 0):
                    if signed + 2 + 65 * i < len(o):
                        o[signed + 2 + 65 * i] = 0x5A
            frames = [bytes(o), b"\xff", b"\xff", b"\x00\x00\x00", b"", bytes(o)]
            data = bytes([0x81]) + b"".join(len(f).to_bytes(2, "little") + f for f in frames)
            with open(os.path.join(out, "order_signed_" + c["name"].replace("/", "_")), "wb") as f:
                f.write(data)
            n += 1
            continue
        if c["role"] not in ("device", "cloud"):
            continue
        knobs = 0x04 | (0x01 if c["role"] == "cloud" else 0) | (0x20 if c["phase"] == "handshake" else 0)
        knobs |= 0x40 if c["sessions"] else 0
        data = bytes([knobs]) + b"".join(len(f).to_bytes(2, "little") + f for f in c["frames"])
        with open(os.path.join(out, c["name"].replace("/", "_")), "wb") as f:
            f.write(data)
        # the same frames through the connection, for device cases
        if c["role"] == "device":
            data = bytes([0x80]) + b"".join(len(f).to_bytes(2, "little") + f for f in c["frames"])
            with open(os.path.join(out, "conn_" + c["name"].replace("/", "_")), "wb") as f:
                f.write(data)
        # and after the handshake, the ids moved past the two frames of the handshake (1 and 2), order kept
        if c["role"] == "device" and c["phase"] != "handshake":
            frames = hs + [moved_id(f) for f in c["frames"]]
            data = bytes([0x80]) + b"".join(len(f).to_bytes(2, "little") + f for f in frames)
            with open(os.path.join(out, "ready_" + c["name"].replace("/", "_")), "wb") as f:
                f.write(data)
        n += 1
    print(f"{n} casos viraram sementes em {out}")


if __name__ == "__main__":
    main()
