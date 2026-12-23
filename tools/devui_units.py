#!/usr/bin/env python3
"""devui units: pre-registers in a product the board connected to this machine, with no hand copying of its device_id.

    devui.py units register --port PORT --project-key pk_... [--key-file FILE] [--label TEXT] [--api URL]
                     [--no-reset] [--wait S] [--baud N] [--timeout S]

Opens the serial port, restarts the board by the RTS line (--no-reset: someone presses its button) and reads the line
the SDK writes at each start, `identity <device_id> pk=<public key>` (core, devui_identity_line). The device_id is the
first 128 bits of the SHA-256 of the public key: a line that does not match, corrupted on its way, is not sent. Two
boards are refused too, with nothing sent: the one whose firmware is of another product (the line of the SDK 1.28.0 on
ends in ` product=<first 8 bytes of the SHA-256 of the firmware's project_key>`), and the one that said, before that
line, that it is about to change its identity because its firmware changed product: the device_id it still writes is the
old one. Then
POST <api>/v1/products/<project_key>/units with the board's device_id and public key (thingface-server-cs,
PreRegistro/LineBatch.cs). A unit registered this way is one the maker recognizes: it enters the product whoever pairs
it, also after a factory reset, which keeps the device_id.

The key is a pre-registration one (tfu_..., in the portal: Desenvolvedor > the product > Chaves de pré-registro),
which only registers units; it comes from --key-file (`-`: the standard input) or from DEVUI_PREREG_KEY, never from the
command line, and never goes in a message. The device_id goes to the standard output, everything else to the error
output. The cloud also answers a secret for the unit's QR, which this command throws away and says so: the QR for a
label comes from the portal (a new one can be asked for any unit with no owner).

The firmware must be running and write its log (level info) in this port. Needs pyserial, which esptool and the
ESP-IDF's environment already bring. The exit codes are those of tools/devui.py, and:
   12  the board: the port does not open, no valid identity line came in --wait seconds, or the board is of another
       product or changing to another one; nothing was sent
"""

import argparse
import base64
import hashlib
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    import termios  # what pyserial lets out of a port that went away, on Linux and macOS: no OSError
except ImportError:
    termios = None

import devui  # noqa: E402
from devui import Fail  # noqa: E402

KEY_ENV = "DEVUI_PREREG_KEY"
# thingface-server-cs PreRegistro/PreregModel.cs (KeyPrefix), the rest as the publication key's
KEY_FORMAT = re.compile(r"tfu_[a-z2-7]{26}_[A-Za-z0-9_-]{43}")
# the whole line, to its end: what comes after the key says the product (devui_identity_line, SDK 1.28.0)
IDENTITY = re.compile(r"identity ([a-z2-7]{26}) pk=(04[0-9a-f]{128})([^\n]*)\n")
PRODUCT = re.compile(r" product=([0-9a-f]{16})(?![0-9a-f])")
COLOUR = re.compile(r"\x1b\[[0-9;]*m")
# the ports' warning, up to its first letter with an accent; with keep_on_product_change the text is another one
OTHER_PRODUCT = re.compile(r"firmware de outro produto: reset de f")
PORT_ERRORS = (OSError, ValueError) + ((termios.error,) if termios else ())  # serial.SerialException is an OSError
LABEL_MAX = 64
BOARD = 12
PAUSE = 0.1  # the time the RTS holds the board in reset, and between two tries of a port that went away


def say(msg):
    devui.say(msg, "units")


def read_key(key_file):
    where = f"a variável {KEY_ENV}"
    if key_file is None:
        text = os.environ.get(KEY_ENV, "")
        if not text.strip():
            raise Fail(devui.NO_KEY, f"sem a chave de pré-registro: ponha-a na variável de ambiente {KEY_ENV} ou num "
                                     "arquivo indicado por --key-file (nunca na linha de comando); a chave é criada no "
                                     "portal, em Desenvolvedor > o produto > Chaves de pré-registro")
    else:
        where = "a entrada padrão" if key_file == "-" else key_file
        try:
            if key_file == "-":
                text = sys.stdin.read()
            else:
                with open(key_file, encoding="utf-8") as f:
                    text = f.read()
        except (OSError, UnicodeDecodeError) as e:
            raise Fail(devui.NO_KEY, f"não consegui ler a chave de {where}: {e.__class__.__name__}")
    key = text.strip()
    if not KEY_FORMAT.fullmatch(key):
        raise Fail(devui.NO_KEY, f"{where} não traz uma chave de pré-registro (tfu_ seguido do id e do segredo, "
                                 "sozinha); a chave de publicação (bwk_) não serve aqui. Nada foi enviado")
    return key


def device_id_of(pubkey):
    return base64.b32encode(hashlib.sha256(pubkey).digest()[:16]).decode("ascii").lower().rstrip("=")


def open_serial(name, baud):
    """The port, opened with DTR and RTS low: opening it neither restarts the board nor puts it in download mode."""
    try:
        import serial  # only here: the other commands need nothing but the standard library
    except ImportError:
        raise Fail(BOARD, "falta o pyserial neste Python: rode no ambiente do ESP-IDF ou do esptool, que já o trazem, ou "
                          "instale-o (python -m pip install pyserial)")
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = name, baud, 0.2
    s.dtr = False
    s.rts = False
    s.open()
    return s


def restart(port):
    port.dtr = False
    port.rts = True
    port.dtr = port.dtr  # on Windows the USB-Serial/JTAG only sends the RTS along with the DTR
    time.sleep(PAUSE)
    port.rts = False
    port.dtr = port.dtr


def close(port):
    try:
        port.close()
    except PORT_ERRORS:
        pass


def product_of(rest):
    """The mark of the firmware's product in what follows the key: "" when the line has none, None when it is damaged."""
    rest = COLOUR.sub("", rest).rstrip()
    m = PRODUCT.match(rest)
    return m.group(1) if m else None if rest else ""


def read_identity(open_port, name, baud, reset, wait, project_key):
    """(device_id, public key in hex) of the board in the port, or Fail(BOARD). The port may go away in the restart (a
    chip with USB of its own): it is opened again, with no other restart."""
    try:
        port = open_port(name, baud)
    except PORT_ERRORS as e:
        raise Fail(BOARD, f"não consegui abrir a porta {name}: {e}. Confira o nome e se o monitor serial está fechado")
    bad, changing, text = False, False, ""
    product = hashlib.sha256(project_key.encode("utf-8")).hexdigest()[:16]
    try:
        try:
            port.reset_input_buffer()
            if reset:
                restart(port)
        except PORT_ERRORS:
            close(port)
            port = None
        until = time.monotonic() + wait
        while time.monotonic() < until:
            try:
                if port is None:
                    port = open_port(name, baud)
                chunk = port.read(256)
            except PORT_ERRORS:
                if port is not None:
                    close(port)
                port, text = None, ""
                time.sleep(PAUSE)
                continue
            text += chunk.decode("ascii", "replace")
            changing = changing or OTHER_PRODUCT.search(text) is not None
            for m in IDENTITY.finditer(text):
                mark = product_of(m.group(3))
                if mark is None or device_id_of(bytes.fromhex(m.group(2))) != m.group(1):
                    bad = True
                    continue
                if mark and mark != product:
                    raise Fail(BOARD, f"o firmware desta placa não é do produto {project_key}: a marca do project_key que "
                                      "ela escreve é outra. Grave o firmware deste produto, ou confira o --project-key. "
                                      "Nada foi enviado")
                if changing:
                    raise Fail(BOARD, "a placa tinha o firmware de outro produto e vai trocar de identidade (reset de "
                                      f"fábrica): o device_id que ela escreveu agora, {m.group(1)}, deixa de valer. "
                                      "Com a placa na internet, espere ela terminar a troca e reiniciar, ou apague a "
                                      "flash e grave de novo; depois rode este comando outra vez. Nada foi enviado")
                return m.group(1), m.group(2)
            text = text[-512:]  # more than one line of identity
    finally:
        if port is not None:
            close(port)
    if bad:
        raise Fail(BOARD, "a linha de identidade que chegou não confere com a chave pública dela (chegou corrompida?): "
                          "tente de novo, com outro cabo se repetir. Nada foi enviado")
    raise Fail(BOARD, f"a placa não escreveu a linha \"identity ...\" em {wait:g} s: ela precisa estar com o firmware do "
                      "ThingFace rodando, com o log em nível info nesta porta (e na velocidade de --baud). Se ela não "
                      "reiniciou sozinha, use --no-reset e aperte o botão de reset. Nada foi enviado")


def answer(status, headers, raw, device):
    """OK (saying what happened), or Fail with the exit code of the cloud's answer."""
    v = devui.body_json(raw)
    err = v.get("error") if isinstance(v.get("error"), str) else ""
    wait = devui.wait_text(devui.retry_after(headers))
    if status == 201:
        def has(name):
            rows = v.get(name)
            return next((r for r in rows if isinstance(r, dict) and r.get("device_id") == device), None) \
                if isinstance(rows, list) else None

        if has("accepted"):
            say(f"placa {device} pré-registrada: ela entra no produto quando for pareada, também depois de um reset de "
                "fábrica. O QR da etiqueta não é mostrado aqui: gere-o no portal, no Pré-registro do produto")
            return devui.OK
        why = (has("refused") or {}).get("error")
        if why == "already_registered":
            say(f"a placa {device} já estava pré-registrada neste produto; nada mudou")
            return devui.OK
        if why == "owned":
            raise Fail(devui.BUNDLE_REFUSED, f"a placa {device} já tem dono, e por isso não se pré-registra. Se ela não "
                                             "está no produto, aceite-a no portal, em Placas para reconhecer")
        if isinstance(why, str) and why:
            raise Fail(devui.BUNDLE_REFUSED, f"a nuvem recusou a placa {device}: {why}; nada mudou")
        raise Fail(devui.UNEXPECTED, f"a nuvem não disse se registrou a placa {device}: o --api aponta para outro "
                                     "servidor? Confira no Pré-registro do produto")
    if status == 401:
        raise Fail(devui.KEY_REFUSED, "chave recusada (401): não é uma chave de pré-registro deste produto, venceu, foi "
                                      "revogada, ou a conta está suspensa; nada mudou")
    if status == 409 and err == "prereg_limit":
        raise Fail(devui.BUNDLE_REFUSED, f"a conta chegou ao teto de unidades aguardando o pareamento "
                                         f"({v.get('awaiting')} de {v.get('max')}); nada mudou")
    if status in (400, 409, 413, 422):
        raise Fail(devui.BUNDLE_REFUSED, f"recusado pela nuvem ({status}{', ' + err if err else ''}); nada mudou")
    if status == 429:
        raise Fail(devui.DAILY_LIMIT, f"pedidos demais agora (429){wait}")
    if status == 503:
        raise Fail(devui.UNAVAILABLE, f"a nuvem está indisponível agora (503){wait}")
    if 300 <= status < 400:
        raise Fail(devui.UNEXPECTED, f"a API respondeu um redirecionamento ({status}), que a CLI não segue com a chave; "
                                     "confira o --api")
    raise Fail(devui.UNEXPECTED, f"resposta inesperada da nuvem ({status}{', ' + err if err else ''}): confira o --api")


def register(a, open_port):
    # everything this machine can check comes before the board is restarted
    url = devui.api_url(a.api, a.project_key, "units")
    label = a.label.strip()
    if len(label) > LABEL_MAX or not label.isprintable():
        raise Fail(devui.USAGE, f"--label tem no máximo {LABEL_MAX} caracteres, numa linha só")
    key = read_key(a.key_file)
    if a.no_reset:
        say(f"aperte o botão de reset da placa em {a.port} (espero {a.wait:g} s)")
    device, pubkey = read_identity(open_port, a.port, a.baud, not a.no_reset, a.wait, a.project_key)
    unit = {"device_id": device, "public_key": pubkey}
    if label:
        unit["label"] = label
    body = json.dumps({"units": [unit]}, separators=(",", ":")).encode("ascii")
    status, headers, raw = devui.request(url, "POST", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }, body, a.timeout)
    rc = answer(status, headers, raw, device)
    print(device)
    return rc


def seconds(text):
    v = float(text)
    if not 0 < v <= 3600:
        raise argparse.ArgumentTypeError("de 0 a 3600 segundos")
    return v


def main(argv, open_port=open_serial):
    if any(devui.KEY_LOOKALIKE.search(x) for x in argv):
        say(f"a chave não vai na linha de comando (fica visível na lista de processos): use a variável {KEY_ENV} ou "
            "--key-file; nada foi enviado. Se ela ficou no histórico do shell, revogue-a no portal")
        return devui.USAGE
    ap = argparse.ArgumentParser(prog="devui units", allow_abbrev=False, description="As unidades do produto.")
    sub = ap.add_subparsers(dest="action", required=True)
    r = sub.add_parser("register", allow_abbrev=False,
                       help="lê a identidade da placa pelo cabo e a pré-registra no produto")
    r.add_argument("--port", required=True, help="a porta serial da placa (COMx, /dev/ttyUSB0)")
    r.add_argument("--project-key", required=True, help="o project_key do produto (pk_...)")
    r.add_argument("--key-file", help="arquivo só com a chave de pré-registro (- lê da entrada padrão); sem ele, a "
                                      f"variável {KEY_ENV}")
    r.add_argument("--label", default="", help="a etiqueta da unidade no portal (o número de série, por exemplo)")
    r.add_argument("--no-reset", action="store_true", help="não reinicia a placa: espera o botão de reset dela")
    r.add_argument("--wait", type=seconds, default=30.0, help="segundos de espera pela placa (padrão: 30)")
    r.add_argument("--baud", type=int, default=115200, help="a velocidade da serial (padrão: 115200)")
    r.add_argument("--api", default=devui.DEFAULT_API, help=f"a API da nuvem (padrão: {devui.DEFAULT_API})")
    r.add_argument("--timeout", type=float, default=60.0, help="segundos de espera pela nuvem (padrão: 60)")
    try:
        a = ap.parse_args(argv)
    except SystemExit as e:
        return devui.USAGE if e.code else devui.OK
    try:
        return register(a, open_port)
    except Fail as e:
        say(str(e))
        return e.code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
