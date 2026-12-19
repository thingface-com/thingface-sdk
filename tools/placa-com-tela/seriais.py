"""As portas seriais do tools/placa-com-tela: cada uma lida numa thread, com cada linha carimbada com o tempo desde o
começo e gravada num log, e o roteiro esperando por uma linha que case com uma expressão.

A porta abre sem mexer no DTR e no RTS (a placa não reinicia ao abrir). Precisa do pyserial.
"""
import re
import threading
import time

import serial

ANSI = re.compile(r"\x1b\[[0-9;]*m")


class Porta:
    def __init__(self, nome, apelido, log, t0, eco=True, segredos=()):
        self.nome, self.apelido, self.log, self.t0, self.eco = nome, apelido, log, t0, eco
        self.segredos = [s for s in segredos if s]
        self.linhas = []  # (t, texto)
        self.cond = threading.Condition()
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = nome, 115200, 0.2
        self.s.dtr = False
        self.s.rts = False
        self.s.open()
        self.vivo = True
        self.th = threading.Thread(target=self._ler, daemon=True)
        self.th.start()

    def esconder(self, texto):
        for s in self.segredos:
            texto = texto.replace(s, "<senha>")
        return texto

    def _ler(self):
        resto = b""
        while self.vivo:
            try:
                resto += self.s.read(4096)
            except serial.SerialException:
                time.sleep(0.5)  # uma porta USB-JTAG some no reinício; a CH340/CH343 não
                continue
            while b"\n" in resto:
                crua, resto = resto.split(b"\n", 1)
                texto = ANSI.sub("", crua.decode("utf-8", "replace").rstrip("\r"))
                t = time.time() - self.t0
                texto = self.esconder(texto)
                with self.cond:
                    self.linhas.append((t, texto))
                    self.cond.notify_all()
                linha = f"{t:8.2f} {self.apelido:7} {texto}"
                if self.log:
                    self.log.write(linha + "\n")
                    self.log.flush()
                if self.eco:
                    print(linha, flush=True)

    def mandar(self, texto, mostrar=None):
        """Manda uma linha. `mostrar`: o que vai para o log no lugar dela (uma senha nunca vai)."""
        self.s.write((texto + "\n").encode("utf-8"))
        t = time.time() - self.t0
        visto = mostrar if mostrar is not None else self.esconder(texto)
        linha = f"{t:8.2f} {self.apelido:7} >> {visto}"
        if self.log:
            self.log.write(linha + "\n")
            self.log.flush()
        if self.eco:
            print(linha, flush=True)

    def marca(self):
        """A posição de agora: esperar(..., desde=marca) só olha o que chegar depois."""
        with self.cond:
            return len(self.linhas)

    def esperar(self, padrao, timeout, desde=None):
        """A primeira linha (desde `desde`) que casa com `padrao`: (t, texto, match), ou None no timeout."""
        rx = re.compile(padrao)
        i = self.marca() if desde is None else desde
        fim = time.time() + timeout
        with self.cond:
            while True:
                while i < len(self.linhas):
                    t, texto = self.linhas[i]
                    i += 1
                    m = rx.search(texto)
                    if m:
                        return t, texto, m
                resta = fim - time.time()
                if resta <= 0:
                    return None
                self.cond.wait(min(resta, 0.5))

    def todas(self, padrao, desde=0):
        rx = re.compile(padrao)
        with self.cond:
            return [(t, x, rx.search(x)) for t, x in self.linhas[desde:] if rx.search(x)]

    def reiniciar(self):
        """EN em nível baixo pelo RTS (CH340/CH343 de uma DevKit ou da CYD)."""
        self.s.rts = True
        time.sleep(0.2)
        self.s.rts = False

    def fechar(self):
        self.vivo = False
        self.th.join(timeout=1)
        self.s.close()


def ler_wifi(caminho):
    """ssid= e senha= de um arquivo (uma linha "ssid=..." e outra "senha=...") (nunca impressos)."""
    d = {}
    with open(caminho, encoding="utf-8") as f:
        for linha in f:
            if "=" in linha:
                k, v = linha.rstrip("\r\n").split("=", 1)
                d[k.strip()] = v
    return d["ssid"], d["senha"]
