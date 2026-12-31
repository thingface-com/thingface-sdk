"""A cloud of the tests, for the computer port: TLS with a root of its own, the WebSocket and the device's leg of devui.1,
as little of it as the scenarios of tests/test_pc_sdk.py need. It checks what a gateway checks of a HELLO: the signature over
the transcript, by the key whose hash is the device_id."""

import base64
import datetime
import hashlib
import os
import queue
import select
import socket
import ssl
import struct
import threading
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils
from cryptography.x509.oid import NameOID

UTC = datetime.timezone.utc


def _name(cn):
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


class Autoridade:
    """root -> intermediate -> leaf, P-256."""

    def __init__(self, folder):
        self.folder = folder
        now = datetime.datetime.now(UTC)
        self.root_key, self.root = self._cert("raiz", None, None, now - datetime.timedelta(days=30),
                                              now + datetime.timedelta(days=3650), True)
        self.int_key, self.int = self._cert("intermediaria", self.root_key, self.root, now - datetime.timedelta(days=20),
                                            now + datetime.timedelta(days=1000), True)
        self.roots = os.path.join(folder, "raizes.pem")
        with open(self.roots, "wb") as f:
            f.write(self.root.public_bytes(serialization.Encoding.PEM))

    @staticmethod
    def _cert(cn, key, issuer, start, end, ca, san=None):
        k = ec.generate_private_key(ec.SECP256R1())
        b = (x509.CertificateBuilder().subject_name(_name(cn)).issuer_name(issuer.subject if issuer else _name(cn))
             .public_key(k.public_key()).serial_number(x509.random_serial_number()).not_valid_before(start)
             .not_valid_after(end).add_extension(x509.BasicConstraints(ca, None), True))
        if san:
            b = b.add_extension(x509.SubjectAlternativeName([x509.DNSName(san)]), False)
        return k, b.sign(key or k, hashes.SHA256())

    def folha(self, start_days=-1, end_days=90, san="localhost"):
        now = datetime.datetime.now(UTC)
        k, c = self._cert("folha", self.int_key, self.int, now + datetime.timedelta(days=start_days),
                          now + datetime.timedelta(days=end_days), False, san)
        path = os.path.join(self.folder, f"folha-{x509.random_serial_number():x}.pem")
        with open(path, "wb") as f:
            f.write(k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                    serialization.NoEncryption()))
            for x in (c, self.int):
                f.write(x.public_bytes(serialization.Encoding.PEM))
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(path)
        return ctx


def tlv(t, v):
    return struct.pack("<BH", t, len(v)) + v


def tlvs(b):
    out, i = {}, 0
    while i < len(b):
        t, n = struct.unpack_from("<BH", b, i)
        out[t] = b[i + 3:i + 3 + n]
        i += 3 + n
    return out


class Conexao:
    """One connection, after the upgrade. The frames of the device go to `quadros` (type, flags, session, id, payload)."""

    def __init__(self, nuvem, s):
        self.nuvem, self.s = nuvem, s
        self.s.setblocking(False)
        self.vez = threading.Lock()
        self.id, self.lock = 0, threading.Lock()
        self.quadros, self.rtc = queue.Queue(), queue.Queue()  # rtc: the RTC frames, of tests/test_pc_direct.py
        self.fechou = None  # the close code received, 0 when the socket just ended
        self.fim = threading.Event()
        self.hello, self.device_id = {}, None
        self.mudo = False
        self.le = threading.Event()  # cleared, it reads nothing more, and the network backs up
        self.le.set()
        self.buf = b""
        self.pings = 0

    def _um_por_vez(self, f, escreve=False, timeout=60):
        """f() on the socket, tried again when it can go on. A TLS connection is not for two threads at once, and here one reads
        while others write: with both inside OpenSSL, recv said now and then that the connection had ended, with the device still
        there (30/12/2026). The wait is out of the lock, so that who writes never holds who reads."""
        fim = time.monotonic() + timeout
        while True:
            with self.vez:
                try:
                    return f()
                except ssl.SSLWantReadError:
                    le = True
                except ssl.SSLWantWriteError:
                    le = False
                except BlockingIOError:  # a socket with no TLS, or one that just ended
                    le = not escreve
            resta = fim - time.monotonic()
            try:
                if resta <= 0 or not any(select.select([self.s] if le else [], [] if le else [self.s], [], resta)):
                    raise TimeoutError
            except ValueError:  # closed meanwhile
                raise ConnectionError from None

    def escreve(self, b):
        while b:
            b = b[self._um_por_vez(lambda: self.s.send(b), escreve=True):]

    def _exact(self, n):
        while len(self.buf) < n:
            self.le.wait()
            d = self._um_por_vez(lambda: self.s.recv(65536))
            if not d:
                raise ConnectionError
            self.buf += d
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def quadro_ws(self, op, p, fin=True):
        h = bytes([(0x80 if fin else 0) | op])
        h += bytes([len(p)]) if len(p) < 126 else bytes([126]) + struct.pack(">H", len(p))
        with self.lock:
            self.escreve(h + p)

    def manda(self, tipo, payload=b"", flags=0, sessao=0, id=None):
        if id is None:
            self.id += 1
            id = self.id
        self.quadro_ws(2, struct.pack("<BBHI", tipo, flags, sessao, id) + payload)
        return id

    def abre(self):
        head = b""
        while b"\r\n\r\n" not in head:
            head += self._exact(1)
        linhas = head.decode().split("\r\n")
        self.http = {k.lower(): v.strip() for k, v in (l.split(":", 1) for l in linhas[1:] if ":" in l)}
        aceite = base64.b64encode(hashlib.sha1((self.http["sec-websocket-key"] +
                                                "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        if self.nuvem.aceite_errado:
            aceite = ("y" if aceite[0] == "x" else "x") + aceite[1:]
        nonce, conn_id = os.urandom(32), os.urandom(8)
        self.id = 1
        chal = struct.pack("<BBHI", 1, 0, 0, 1) + tlv(1, nonce) + tlv(2, conn_id) + tlv(3, struct.pack("<Q", int(time.time() * 1000)))
        resp = ("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                f"SEC-websocket-ACCEPT: {aceite}\r\nSec-WebSocket-Protocol: devui.1\r\n\r\n").encode()
        if self.nuvem.recusa:
            self.escreve(b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n")
            raise ConnectionError
        # the CHALLENGE in the same record as the 101: the client must not lose it
        chal = bytes([0x82, len(chal)]) + chal
        if self.nuvem.separado:
            self.escreve(resp)
            time.sleep(0.2)
            self.escreve(chal)
        else:
            self.escreve(resp + self.nuvem.antes + chal)
        t, _, _, _, p = self._quadro()
        assert t == 2, t
        self.hello = tlvs(p)
        fim = p.rindex(tlv(5, self.hello[5]))
        assinado = p[:fim] + p[fim + 67:]
        pub = self.hello[4]
        did = hashlib.sha256(pub).digest()[:16]
        self.device_id = base64.b32encode(did).decode().lower().rstrip("=")
        assert self.http["devui-device"] == self.device_id
        host = b"localhost"
        msg = b"devui.1/hello\0" + nonce + did + bytes([len(host)]) + host + conn_id + assinado
        sig = utils.encode_dss_signature(int.from_bytes(self.hello[5][:32], "big"), int.from_bytes(self.hello[5][32:], "big"))
        self.chave = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), pub)
        self.chave.verify(sig, msg, ec.ECDSA(hashes.SHA256()))

    def ack(self):
        n = self.nuvem
        p = tlv(0x50, bytes([1 if n.dono else 0]))
        p += tlv(0x51, struct.pack("<H", n.ping)) + tlv(0x52, struct.pack("<H", n.pong)) + tlv(0x54, struct.pack("<I", 5000))
        p += tlv(0x55, struct.pack("<I", n.janela)) + tlv(0x56, struct.pack("<H", 8192))
        if n.msgs:
            p += tlv(0x57, struct.pack("<H", n.msgs))
        p += tlv(0x5B, b"https://exemplo.teste/p")
        if n.dono:
            p += tlv(0x59, bytes([8])) + tlv(0x5D, struct.pack("<I", n.geracao)) + tlv(0x82, struct.pack("<HH", 10, 360))
            p += tlv(0xB0, struct.pack("<HH", 5, 10))
            if n.avisos:
                p += tlv(0xCE, struct.pack("<5H", *n.avisos))
            if 0x30 in self.hello:
                p += tlv(0x34, bytes([n.bundle])) + (tlv(0x35, struct.pack("<I", 0)) if n.bundle == 2 else b"")
        if n.posse is not None:
            p += self._assina(0x5F, b"devui.1/owner\0") if n.dono else self._assina(0x66, b"devui.1/unown\0")
        if n.cota and struct.unpack("<H", self.hello.get(0x25, b"\0\0")[:2])[0] & 0x400:
            p += tlv(0x84, struct.pack("<HH", *n.cota))
        self.manda(3, p)

    def _assina(self, tipo, dominio):
        """OWNER_SIG, or UNOWN_SIG, which begins with the generation that ends (spec §13c.7 and §13c.8)."""
        ger = struct.pack("<I", self.nuvem.geracao)
        did = hashlib.sha256(self.hello[4]).digest()[:16]
        k = self.nuvem.posse
        ponto = k.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        r, s = utils.decode_dss_signature(k.sign(dominio + did + ger, ec.ECDSA(hashes.SHA256())))
        return tlv(tipo, (ger if tipo == 0x66 else b"") + hashlib.sha256(ponto).digest()[:8] +
                   r.to_bytes(32, "big") + s.to_bytes(32, "big"))

    def _ws(self):
        """The next whole message: a client may send one in pieces (the ESP32's does, of 1024 B), with a ping between them."""
        partes = None
        while True:
            b0, b1 = self._exact(2)
            n = b1 & 127
            if n == 126:
                n = struct.unpack(">H", self._exact(2))[0]
            assert b1 & 128, "quadro do cliente sem máscara"
            m, p = self._exact(4), self._exact(n)
            p = (int.from_bytes(p, "little") ^ int.from_bytes((m * (n // 4 + 1))[:n], "little")).to_bytes(n, "little")
            op = b0 & 15
            if op == 9:
                self.pings += 1
                if not self.mudo:
                    self.quadro_ws(10, p)
            elif op == 8:
                self.fechou = struct.unpack(">H", p[:2])[0] if len(p) >= 2 else 1005
                raise ConnectionError
            else:
                assert op == (2 if partes is None else 0), f"quadro WebSocket {op} fora de ordem"
                partes = (partes or b"") + p
                if b0 & 128:
                    return partes

    def _quadro(self):
        p = self._ws()
        return (*struct.unpack_from("<BBHI", p), p[8:])

    def corre(self):
        try:
            self.abre()
            if self.nuvem.trava_no_ack:
                time.sleep(30)
            self.ack()
            self.nuvem.conexoes.put(self)
            while True:
                q = self._quadro()
                if self.nuvem.credito and q[0] in (0x20, 0x31) and q[4]:
                    self.manda(0x22, tlv(0x70, struct.pack("<I", len(q[4]))))
                (self.rtc if q[0] == 0x2C else self.quadros).put(q)
        except (ConnectionError, OSError, ssl.SSLError):
            pass
        except AssertionError as e:
            self.nuvem.erros.append(repr(e))
        finally:
            if self.fechou is None:
                self.fechou = 0
            self.fim.set()
            self.derruba()

    def derruba(self):
        """The socket goes with no close frame, as a network that fell."""
        try:
            with self.vez:
                self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        # the reader out of it first (its own call comes with fim set): closed under it, the number goes to the next socket of
        # the test, and what its TLS still reads and writes lands there
        self.fim.wait(3)
        self.s.close()

    def fecha(self, code):
        self.quadro_ws(8, struct.pack(">H", code))
        self.fim.wait(3)
        self.derruba()

    def espera(self, tipo, timeout=8):
        """The next frame of the type, those before it dropped."""
        fim = time.monotonic() + timeout
        while True:
            q = self.quadros.get(timeout=max(0.01, fim - time.monotonic()))
            if q[0] == tipo:
                return q

    def mensagem(self, timeout=8):
        """A whole DATA of the device: (flags, session, id, bytes, how many frames)."""
        partes = []
        while True:
            _, f, s, i, p = self.espera(0x20, timeout)
            partes.append(p)
            if not f & 1:
                return f, s, i, b"".join(partes), len(partes)

    def sessao(self, s, papel=1, extra=b""):
        self.manda(0x10, tlv(0x60, bytes([papel])) + tlv(0x61, b"usuario" + bytes([papel])) + extra, sessao=s)

    def dado(self, s, p, flags=4, tam=8000):
        i = self.id = self.id + 1
        for k in range(0, max(1, len(p)), tam):
            self.manda(0x20, p[k:k + tam], flags | (1 if k + tam < len(p) else 0), s, i)
        return i


class Picado:
    """A network that brings what the server sends in two halves, one after the other."""

    def __init__(self, porta):
        self.srv, self.destino = socket.create_server(("127.0.0.1", 0)), porta
        self.porta = self.srv.getsockname()[1]
        threading.Thread(target=self._aceita, daemon=True).start()

    def _aceita(self):
        while True:
            try:
                a, _ = self.srv.accept()
                b = socket.create_connection(("127.0.0.1", self.destino))
            except OSError:
                return
            for s in (a, b):
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=self._leva, args=(a, b, False), daemon=True).start()
            threading.Thread(target=self._leva, args=(b, a, True), daemon=True).start()

    @staticmethod
    def _leva(de, para, em_dois):
        try:
            while d := de.recv(65536):
                if em_dois and len(d) > 1:
                    para.sendall(d[:len(d) // 2])
                    time.sleep(0.06)
                    d = d[len(d) // 2:]
                para.sendall(d)
        except OSError:
            pass
        for s in (de, para):
            s.close()

    def fecha(self):
        self.srv.close()


class Deposito:
    """The storage of the files: an HTTPS server that takes PUTs. corta: the n-th PUT ends half way."""

    def __init__(self, ctx, corta=0, recusa=False):
        self.recusa = recusa  # 403 as soon as the request comes, and the end, with the part still on its way
        self.srv = socket.create_server(("127.0.0.1", 0))
        self.porta, self.ctx, self.corta = self.srv.getsockname()[1], ctx, corta
        self.partes, self.puts = {}, 0
        threading.Thread(target=self._aceita, daemon=True).start()

    def _aceita(self):
        while True:
            try:
                s, _ = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self._uma, args=(s,), daemon=True).start()

    def _uma(self, s):
        try:
            s = self.ctx.wrap_socket(s, server_side=True)
            b = b""
            while b"\r\n\r\n" not in b:
                b += s.recv(65536)
            head, corpo = b.split(b"\r\n\r\n", 1)
            self.puts += 1
            n = int([l.split(b":")[1] for l in head.split(b"\r\n") if l.lower().startswith(b"content-length")][0])
            assert head.startswith(b"PUT /b/") and b"?sig=a%2Fb HTTP/1.1" in head, head[:100]
            if self.recusa:
                s.sendall(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                s.shutdown(socket.SHUT_WR)  # its side ends first, so the next write there finds a reset, not a wait
                time.sleep(0.3)
                s.close()
                return
            if self.puts == self.corta:
                n = n // 2
            while len(corpo) < n:
                d = s.recv(1 << 20)
                if not d:
                    return
                corpo += d
            if self.puts == self.corta:
                s.close()
                return
            self.partes[int(head.split(b"?")[0].split(b"/")[-1])] = corpo
            s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
            s.close()
        except (OSError, ssl.SSLError):
            pass


class Nuvem:
    def __init__(self, ctx, dono=True, trava=None, ipv6=True):
        self.dono, self.geracao = dono, 7
        self.ping, self.pong, self.janela, self.bundle = 30, 75, 65535, 0
        self.credito, self.recusa, self.aceite_errado, self.trava_no_ack = True, False, False, False
        self.posse = None  # the private key of a cloud that signs who owns the device, and that nobody does any more
        self.cota = None  # (messages a second, the largest payload): this cloud takes the binary contract (P95)
        self.avisos = None  # NOTIFY_QUOTA, five numbers: this cloud takes the notices to the phones (P96)
        self.msgs = 0  # QUOTA_MSGS_PER_S, of the DATA and the answers; 0: none, as the cloud's own standard
        self.separado = False  # the CHALLENGE in a record of its own, after the 101
        self.antes = b""  # frames in the record of the 101, before the CHALLENGE
        self.trava = trava  # "tcp": accepts and says nothing
        self.ctx = ctx
        self.conexoes, self.erros, self.tentativas = queue.Queue(), [], 0
        self.socks = []
        s4 = socket.create_server(("127.0.0.1", 0))
        self.porta = s4.getsockname()[1]
        self.socks.append(s4)
        if ipv6:
            try:
                self.socks.append(socket.create_server(("::1", self.porta), family=socket.AF_INET6))
            except OSError:
                pass
        for s in self.socks:
            threading.Thread(target=self._aceita, args=(s,), daemon=True).start()

    def pouca_janela(self):
        """A small receive window, for the device's socket to fill, before the first connection. With segments of a real network:
        the loopback's, of up to 64 KB, do not fit in it, and Linux then sends one at each turn of its persist timer (200 ms),
        about 64 KB/s, for the rest of the connection."""
        for s in self.socks:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 16384)
            if os.name == "posix":
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_MAXSEG, 1448)

    def _aceita(self, srv):
        while True:
            try:
                s, _ = srv.accept()
            except OSError:
                return
            self.tentativas += 1
            threading.Thread(target=self._uma, args=(s,), daemon=True).start()

    def _uma(self, s):
        if self.trava == "tcp":
            time.sleep(60)
            return
        try:
            s.settimeout(60)
            t = self.ctx.wrap_socket(s, server_side=True)
        except (OSError, ssl.SSLError):
            return
        Conexao(self, t).corre()

    def conexao(self, timeout=25):
        return self.conexoes.get(timeout=timeout)

    def fecha(self):
        for s in self.socks:
            s.close()
