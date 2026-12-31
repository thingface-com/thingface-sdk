#!/usr/bin/env python3
"""The WebRTC library of the direct channel (ports/pc/src/direct.c): what the DataChannel needs of libdatachannel, copied to
third_party/rtc as it is there but for CHANGES, with nothing of media nor of its WebSocket.

    python tools/third_party_rtc.py <a clone of libdatachannel at COMMIT, with its submodules>
    python tools/third_party_rtc.py --check     the files are the ones of ORIGIN.txt, by their SHA-256

libdatachannel and libjuice are MPL-2.0 (file by file: a change of ours in one of them is published with it), usrsctp is
BSD-3-Clause and plog MIT; each one's licence goes along."""

import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "third_party", "rtc")
COMMIT = "af4d275e6a61ba3da7ed83dec8d2edb63f51a2bc"  # v0.25.0
SRC = ("candidate capi channel configuration datachannel description global iceudpmuxlistener mediahandler message peerconnection rtp track").split()
IMPL_OUT = ("dtlssrtptransport http httpproxytransport pollinterrupter pollservice sha tcpserver tcptransport tlstransport "
            "verifiedtlstransport websocket websocketserver wshandshake wstransport").split()

# what we change in it, each once: (file, before, after)
CHANGES = [
    # the thread that opens the channels and the one that receives gave the messages of one channel to the callback at the same
    # time, each with its own in hand: two pieces changed places, and the program got a message of the right size with them swapped
    ("libdatachannel/src/impl/channel.cpp", "\t\treturn;\n\n\twhile (messageCallback) {",
     "\t\treturn;\n\n\tstd::lock_guard lock(mFlushMutex); // ThingFace: one thread at a time, or two messages change places\n"
     "\twhile (messageCallback) {"),
    ("libdatachannel/src/impl/channel.hpp", "\tstd::atomic<bool> mOpenTriggered = false;\n",
     "\tstd::atomic<bool> mOpenTriggered = false;\n"
     "\tstd::recursive_mutex mFlushMutex; // ThingFace: see flushPendingMessages\n"),
]


def digest(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def listed():
    return sorted(os.path.relpath(os.path.join(d, f), OUT).replace(os.sep, "/")
                  for d, _, fs in os.walk(OUT) for f in fs if f != "ORIGIN.txt")


def take(src):
    got = subprocess.run(["git", "-C", src, "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
    if got != COMMIT:
        sys.exit(f"third_party_rtc: {src} is at {got}, not {COMMIT}")
    shutil.rmtree(OUT, ignore_errors=True)

    def put(rel, to):
        t = os.path.join(OUT, to)
        os.makedirs(os.path.dirname(t), exist_ok=True)
        with open(os.path.join(src, rel), "rb") as f, open(t, "wb") as g:
            g.write(f.read().replace(b"\r\n", b"\n"))

    def tree(rel, to, keep):
        for d, _, fs in os.walk(os.path.join(src, rel)):
            for f in fs:
                p = os.path.relpath(os.path.join(d, f), src).replace(os.sep, "/")
                if f.endswith((".c", ".cpp", ".h", ".hpp")) and keep(f):
                    put(p, to + p[len(rel):])

    tree("include", "libdatachannel/include", lambda f: True)
    for n in SRC:
        put(f"src/{n}.cpp", f"libdatachannel/src/{n}.cpp")
    tree("src/impl", "libdatachannel/src/impl", lambda f: f.endswith(".hpp") or f[:-4] not in IMPL_OUT)
    tree("deps/libjuice/include", "libjuice/include", lambda f: True)
    tree("deps/libjuice/src", "libjuice/src", lambda f: True)
    tree("deps/usrsctp/usrsctplib", "usrsctp/usrsctplib", lambda f: True)
    tree("deps/plog/include", "plog/include", lambda f: True)
    for a, b in (("LICENSE", "libdatachannel/LICENSE"), ("deps/libjuice/LICENSE", "libjuice/LICENSE"),
                 ("deps/usrsctp/LICENSE.md", "usrsctp/LICENSE.md"), ("deps/plog/LICENSE", "plog/LICENSE")):
        put(a, b)
    for f, a, b in CHANGES:
        with open(os.path.join(OUT, f), "r+", encoding="utf-8", newline="") as g:
            t = g.read()
            if t.count(a) != 1:
                sys.exit(f"third_party_rtc: the change of {f} does not fit any more")
            g.seek(0)
            g.write(t.replace(a, b))
    with open(os.path.join(OUT, "ORIGIN.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write(f"https://github.com/paullouisageneau/libdatachannel {COMMIT} (v0.25.0), with CHANGES of tools/third_party_rtc.py\n")
        f.writelines(f"{digest(os.path.join(OUT, p))}  {p}\n" for p in listed())


def check():
    with open(os.path.join(OUT, "ORIGIN.txt"), encoding="utf-8") as f:
        want = dict(reversed(l.rstrip("\n").split("  ", 1)) for l in f.readlines()[1:])
    have = {p: digest(os.path.join(OUT, p)) for p in listed()}
    bad = sorted(p for p in want.keys() | have.keys() if want.get(p) != have.get(p))
    print("third_party_rtc: " + (f"{len(have)} files as in ORIGIN.txt" if not bad else "changed: " + ", ".join(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if sys.argv[1] != "--check":
        take(sys.argv[1])
    sys.exit(check())
