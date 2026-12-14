#!/usr/bin/env python3
"""Publica a pasta do montar.py como os arquivos estáticos de um Worker (F2 T12.3): install.thingface.com.

O Worker não tem código: só arquivos (Workers Static Assets), com os cabeçalhos de `CABECALHOS` (a CSP da página, sem
cache no HTML e no manifesto; o `no-transform` impede a Cloudflare de injetar o beacon do Web Analytics, ligado na zona
inteira, no HTML). O domínio e o Access do host são da Cloudflare, feitos à parte (README, "Publicar").

uso: python publicar.py --site <pasta do montar.py> --segredos <json com conta e token> [--worker thingface-install]
     [--mostrar]
  --segredos  JSON com `conta` e `token` (token de conta com "Workers Scripts: Edit"; fora de qualquer repositório)
  --mostrar   só lista o que iria, sem falar com a Cloudflare

Passos da API (https://developers.cloudflare.com/workers/static-assets/direct-upload/): abre a sessão com o manifesto
(caminho -> hash e tamanho), manda os arquivos que a Cloudflare ainda não tem, em lotes, com o JWT da sessão, e sobe o
Worker com o JWT de conclusão. O hash é o nome do conteúdo para a Cloudflare: 32 hex do sha256 do conteúdo e da
extensão. Confere no fim que cada arquivo publicado responde com o mesmo sha256 (pelo workers.dev do Worker, sem
Access), e sai com 1 se algum não bater.
"""
import argparse
import base64
import hashlib
import json
import mimetypes
import os
import sys
import time
import urllib.error
import urllib.request
import uuid

API = "https://api.cloudflare.com/client/v4"
# o controle (firmware que nunca chega à nuvem) fica só na página local
FORA = ("manifest-controle.json", "firmware/esp32c6-controle/")
CABECALHOS = """/*
  Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'
  X-Content-Type-Options: nosniff
  Referrer-Policy: no-referrer
  X-Robots-Tag: noindex
  Permissions-Policy: serial=(self), usb=(), camera=(), microphone=(), geolocation=()
/
  Cache-Control: no-store, no-transform
/index.html
  Cache-Control: no-store, no-transform
/manifest.json
  Cache-Control: no-store, no-transform
"""


def arquivos(site):
    out = {}
    for raiz, _, nomes in os.walk(site):
        for n in nomes:
            cam = os.path.join(raiz, n)
            rel = os.path.relpath(cam, site).replace(os.sep, "/")
            if rel.startswith(FORA) or rel in FORA or n.startswith("_") or n.startswith("."):
                continue
            with open(cam, "rb") as f:
                dado = f.read()
            ext = os.path.splitext(n)[1].lstrip(".")
            h = hashlib.sha256(dado + ext.encode()).hexdigest()[:32]
            out["/" + rel] = {"hash": h, "size": len(dado), "dado": dado}
    return out


def pede(metodo, url, token, corpo=None, tipo=None):
    req = urllib.request.Request(url, data=corpo, method=metodo, headers={"Authorization": "Bearer " + token})
    if tipo:
        req.add_header("Content-Type", tipo)
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            return json.loads(r.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        raise SystemExit(f"FALHOU: {metodo} {url.split('/client/v4')[-1]}: HTTP {e.code} {e.read()[:400].decode('utf-8', 'replace')}")


def multipart(partes):
    """partes: (nome, nome_do_arquivo ou None, tipo, bytes)."""
    b = "----bw" + uuid.uuid4().hex
    out = []
    for nome, arq, tipo, dado in partes:
        disp = f'form-data; name="{nome}"' + (f'; filename="{arq}"' if arq else "")
        out += [f"--{b}\r\nContent-Disposition: {disp}\r\nContent-Type: {tipo}\r\n\r\n".encode(), dado, b"\r\n"]
    out.append(f"--{b}--\r\n".encode())
    return b"".join(out), "multipart/form-data; boundary=" + b


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--site", required=True)
    ap.add_argument("--segredos", required=True)
    ap.add_argument("--worker", default="thingface-install")  # renomeado de bytewires-install na R6.4 (27/10)
    ap.add_argument("--mostrar", action="store_true")
    a = ap.parse_args()
    fs = arquivos(a.site)
    if "/index.html" not in fs or "/manifest.json" not in fs:
        raise SystemExit("FALHOU: a pasta não tem index.html e manifest.json (rode o montar.py)")
    for c, v in sorted(fs.items()):
        print(f"{v['size']:>9}  {c}")
    if a.mostrar:
        return 0
    with open(a.segredos, encoding="utf-8") as f:
        s = json.load(f)
    conta, token = s["conta"], s["token"]
    base = f"{API}/accounts/{conta}/workers"

    manifesto = {c: {"hash": v["hash"], "size": v["size"]} for c, v in fs.items()}
    r = pede("POST", f"{base}/scripts/{a.worker}/assets-upload-session", token,
             json.dumps({"manifest": manifesto}).encode(), "application/json")["result"]
    jwt, lotes = r["jwt"], r.get("buckets") or []
    por_hash = {v["hash"]: (c, v) for c, v in fs.items()}
    fim = jwt
    for lote in lotes:
        partes = []
        for h in lote:
            c, v = por_hash[h]
            tipo = mimetypes.guess_type(c)[0] or "application/octet-stream"
            partes.append((h, h, tipo, base64.b64encode(v["dado"])))
        corpo, ct = multipart(partes)
        rr = pede("POST", f"{base}/assets/upload?base64=true", jwt, corpo, ct)
        fim = (rr.get("result") or {}).get("jwt") or fim
    print(f"enviados {sum(len(x) for x in lotes)} de {len(fs)} arquivos (os outros a Cloudflare já tinha)")

    meta = {"compatibility_date": "2026-10-01",
            "assets": {"jwt": fim, "config": {"html_handling": "auto-trailing-slash",
                                               "not_found_handling": "404-page", "_headers": CABECALHOS}}}
    corpo, ct = multipart([("metadata", None, "application/json", json.dumps(meta).encode())])
    w = pede("PUT", f"{base}/scripts/{a.worker}", token, corpo, ct)["result"]
    print(f"Worker {a.worker}: {w.get('id')} ({w.get('modified_on')})")

    # o workers.dev do Worker (sem Access) para conferir o conteúdo publicado
    sub = pede("GET", f"{base}/subdomain", token)["result"]["subdomain"]
    pede("POST", f"{base}/scripts/{a.worker}/subdomain", token, json.dumps({"enabled": True}).encode(),
         "application/json")
    url = f"https://{a.worker}.{sub}.workers.dev"
    ruins = len(fs)
    try:  # o workers.dev fica fora do Access: desligado de novo em qualquer saída, até numa exceção
        for tentativa in range(10):
            ruins = 0
            for c, v in sorted(fs.items()):
                try:
                    with urllib.request.urlopen(urllib.request.Request(url + c, headers={"User-Agent": "bw-publicar"}),
                                                timeout=30) as resp:
                        ok = hashlib.sha256(resp.read()).digest() == hashlib.sha256(v["dado"]).digest()
                except (urllib.error.URLError, TimeoutError, OSError):  # HTTPError é um URLError
                    ok = False
                ruins += not ok
            if not ruins:
                break
            time.sleep(3)
    finally:
        pede("POST", f"{base}/scripts/{a.worker}/subdomain", token, json.dumps({"enabled": False}).encode(),
             "application/json")
    print(f"conferidos pelo workers.dev: {len(fs) - ruins} de {len(fs)} iguais; workers.dev desligado de novo")
    return 1 if ruins else 0


if __name__ == "__main__":
    sys.exit(main())
