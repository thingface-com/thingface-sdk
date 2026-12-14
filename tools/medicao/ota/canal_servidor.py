#!/usr/bin/env python3
"""Servidor de teste da vazão do modo canal (T37.4, D-OTA14): WSS mínimo que entrega uma imagem em pedaços de ~1 KB
quando a placa pede, com crédito, no formato que o FW_WANT/FW_CHUNK vão ter (não é o fio devui: é o mesmo padrão de
tráfego por cima de um TLS 1.2 e de um WebSocket).

    python canal_servidor.py gerar                  # chave e certificado de teste em gerado/ e o .h do sketch
    python canal_servidor.py servir [PORTA]         # escuta em 0.0.0.0:PORTA (18443 por padrão)

O certificado é EC P-256 autoassinado, só de teste (a chave fica em gerado/, fora do git). A suíte é a primeira
que o SDK pede no ESP8266 (ECDHE-ECDSA-CHACHA20-POLY1305, TLS 1.2). Cada quadro WebSocket sai num send() próprio, num
registro TLS próprio (o buffer de entrada da placa tem 4 KB, como o do SDK).

Mensagens (binárias, inteiros little-endian):
  placa -> servidor   'S' tamanho:u32 pedaco:u16      começa uma transferência de `tamanho` B em pedaços de `pedaco` B
  servidor -> placa   'I' sha256:32                   o sha256 dos `tamanho` primeiros bytes da imagem
  placa -> servidor   'W' offset:u32 credito:u16      manda `credito` pedaços a partir de `offset` (o FW_WANT)
  servidor -> placa   'C' offset:u32 dados            um pedaço (o FW_CHUNK)
  placa -> servidor   'R' texto                       o resultado da placa, só para o log
A imagem é pseudoaleatória (sha256 em contador), com 0xE9 no primeiro byte, como um .bin do ESP8266.
Cada conexão é registrada no stdout com a hora; encerre pelo PID deste processo (escrito em gerado/servidor.pid)."""

import datetime
import hashlib
import os
import socket
import ssl
import struct
import sys
import threading
import time
import base64

AQUI = os.path.dirname(os.path.abspath(__file__))
GER = os.path.join(AQUI, "gerado")
CERT = os.path.join(GER, "canal_cert.pem")
CHAVE = os.path.join(GER, "canal_chave.pem")
HDR = os.path.join(AQUI, "medicao8266", "src", "cert_teste.h")
IMG_MAX = 1 << 20


def gerar():
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID

    os.makedirs(GER, exist_ok=True)
    k = ec.generate_private_key(ec.SECP256R1())
    nome = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "canal.teste")])
    c = (x509.CertificateBuilder().subject_name(nome).issuer_name(nome).public_key(k.public_key())
         .serial_number(x509.random_serial_number())
         .not_valid_before(datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc))
         .not_valid_after(datetime.datetime(2036, 1, 1, tzinfo=datetime.timezone.utc))
         .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
         .add_extension(x509.SubjectAlternativeName([x509.DNSName("canal.teste")]), critical=False)
         .sign(k, hashes.SHA256()))
    with open(CHAVE, "wb") as f:
        f.write(k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                serialization.NoEncryption()))
    pem = c.public_bytes(serialization.Encoding.PEM).decode("ascii")
    with open(CERT, "w", encoding="ascii", newline="\n") as f:
        f.write(pem)
    linhas = ['"%s\\n"' % ln for ln in pem.strip().splitlines()]
    with open(HDR, "w", encoding="ascii", newline="\n") as f:
        f.write("/* Gerado por canal_servidor.py gerar: o certificado de teste (fora do git). */\n#pragma once\n"
                "static const char CERT_TESTE[] =\n" + "\n".join(linhas) + ";\n")
    print("gerado:", CERT, HDR)


def imagem():
    out = bytearray()
    i = 0
    while len(out) < IMG_MAX:
        out += hashlib.sha256(b"imagem T37.4 %d" % i).digest()
        i += 1
    out[0] = 0xE9
    return bytes(out[:IMG_MAX])


IMG = None


def agora():
    return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]


def ler_exato(s, n):
    b = bytearray()
    while len(b) < n:
        p = s.recv(n - len(b))
        if not p:
            raise ConnectionError("fechou")
        b += p
    return bytes(b)


def ler_quadro(s):
    h = ler_exato(s, 2)
    op, ln = h[0] & 0x0F, h[1] & 0x7F
    mascara = h[1] & 0x80
    if ln == 126:
        ln = struct.unpack(">H", ler_exato(s, 2))[0]
    elif ln == 127:
        ln = struct.unpack(">Q", ler_exato(s, 8))[0]
    m = ler_exato(s, 4) if mascara else b"\0\0\0\0"
    d = bytearray(ler_exato(s, ln))
    for i in range(ln):
        d[i] ^= m[i & 3]
    return op, bytes(d)


def quadro(op, dados):
    n = len(dados)
    if n < 126:
        h = bytes([0x80 | op, n])
    else:
        h = bytes([0x80 | op, 126]) + struct.pack(">H", n)
    return h + dados


def atender(cru, end):
    s = cru
    try:
        req = b""
        while b"\r\n\r\n" not in req:
            p = s.recv(1024)
            if not p:
                return
            req += p
        chave = b""
        for ln in req.split(b"\r\n"):
            if ln.lower().startswith(b"sec-websocket-key:"):
                chave = ln.split(b":", 1)[1].strip()
        aceite = base64.b64encode(hashlib.sha1(chave + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
        s.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  b"Sec-WebSocket-Accept: " + aceite + b"\r\n\r\n")
        print(agora(), end, "aberta", s.version(), s.cipher()[0], flush=True)
        tam, ped, enviados, t0 = 0, 1016, 0, None
        while True:
            op, d = ler_quadro(s)
            if op == 8:
                s.sendall(quadro(8, d[:2]))
                break
            if op == 9:
                s.sendall(quadro(10, d))
                continue
            if not d:
                continue
            if d[:1] == b"S":
                tam, ped = struct.unpack("<IH", d[1:7])
                enviados, t0 = 0, time.time()
                s.sendall(quadro(2, b"I" + hashlib.sha256(IMG[:tam]).digest()))
                print(agora(), end, "inicio", tam, "B em pedacos de", ped, flush=True)
            elif d[:1] == b"W":
                off, cred = struct.unpack("<IH", d[1:7])
                for _ in range(cred):
                    if off >= tam:
                        break
                    n = min(ped, tam - off)
                    s.sendall(quadro(2, b"C" + struct.pack("<I", off) + IMG[off:off + n]))
                    off += n
                    enviados += n
            elif d[:1] == b"R":
                print(agora(), end, "resultado:", d[1:].decode("utf-8", "replace"),
                      "(servidor: %d B em %.2f s)" % (enviados, time.time() - (t0 or time.time())), flush=True)
    except (ConnectionError, OSError, ssl.SSLError) as e:
        print(agora(), end, "erro:", e, flush=True)
    finally:
        try:
            s.close()
        except OSError:
            pass
        print(agora(), end, "fechada", flush=True)


def servir(porta):
    global IMG
    IMG = imagem()
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx.set_ciphers("ECDHE-ECDSA-CHACHA20-POLY1305")
    ctx.load_cert_chain(CERT, CHAVE)
    ls = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("0.0.0.0", porta))
    ls.listen(4)
    with open(os.path.join(GER, "servidor.pid"), "w") as f:
        f.write(str(os.getpid()))
    print(agora(), "escutando em 0.0.0.0:%d, pid %d" % (porta, os.getpid()), flush=True)
    while True:
        c, end = ls.accept()
        c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        try:
            t = ctx.wrap_socket(c, server_side=True)
        except (ssl.SSLError, OSError) as e:
            print(agora(), end, "TLS recusado:", e, flush=True)
            c.close()
            continue
        threading.Thread(target=atender, args=(t, "%s:%d" % end), daemon=True).start()


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "gerar":
        gerar()
    elif len(sys.argv) > 1 and sys.argv[1] == "servir":
        servir(int(sys.argv[2]) if len(sys.argv) > 2 else 18443)
    else:
        print(__doc__)
        sys.exit(2)
