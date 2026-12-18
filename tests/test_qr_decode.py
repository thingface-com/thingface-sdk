#!/usr/bin/env python3
"""devui_qr read back (proposal 2026-12-17-wifi-pelo-celular of the hub, §3.9): the codes tests/test_qr.c writes as PGM
images (test_qr --pgm TEXTFILE FILE) are decoded by OpenCV's QRCodeDetector, which must give the text back. The texts are
the ones the SDK hands out: a pairing link and Wi-Fi QRs of the board's network (every character the format escapes,
and a name with an accent, in UTF-8, passed in a file). The control: one wrong module is repaired by the code's
correction, so the control turns a quarter of the code light, and the decoder must not give the text back.

    python tests/test_qr_decode.py PATH_OF_test_qr

Needs OpenCV (cv2) and numpy: without them the test is not registered (tests/CMakeLists.txt says so)."""

import os
import subprocess
import sys
import tempfile

import cv2
import numpy

TEXTS = [
    "https://app.thingface.com/parear?c=K7QM2XPA",
    "WIFI:T:WPA;S:Horas-3F2A;P:AB\\;CD\\,EF;;",
    "WIFI:T:WPA;S:Contador de horas \\: sala\\\\1;P:H7KX2QNM;;",
    "WIFI:T:WPA;S:Café-3F2A;P:\\\"x\\\";;",
]


def read_pgm(path):
    with open(path, "rb") as f:
        data = f.read()
    head, rest = data.split(b"\n255\n", 1)
    w, h = (int(v) for v in head.split()[1:3])
    return numpy.frombuffer(rest, dtype=numpy.uint8).reshape(h, w).copy()


def decode(img):
    text, _points, _straight = cv2.QRCodeDetector().detectAndDecode(img)
    return text


def main():
    exe = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as d:
        for i, text in enumerate(TEXTS):
            path = os.path.join(d, f"qr{i}.pgm")
            src = os.path.join(d, f"qr{i}.txt")
            with open(src, "wb") as f:
                f.write(text.encode("utf-8"))
            subprocess.run([exe, "--pgm", src, path], check=True)
            img = read_pgm(path)
            got = decode(img)
            if got != text:
                print(f"FALHOU: {text!r} decodificado como {got!r}")
                failures += 1
            else:
                print(f"ok: {text!r}")
            if i == 0:
                # the control: the lower right quarter of the code turned light (8 px a module, 4 of margin)
                n = img.shape[0]
                broken = img.copy()
                broken[n // 2:n - 32, n // 2:n - 32] = 255
                if decode(broken) == text:
                    print("FALHOU: o controle (um quarto do código apagado) ainda decodificou")
                    failures += 1
                else:
                    print("ok: o controle não decodifica")
    print("ok" if failures == 0 else f"{failures} falha(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
