#!/usr/bin/env python3
"""O roteiro da placa com tela (README.md): a configuração de um produto com tela, do primeiro uso ao pareamento,
repetida quantas vezes se quiser, com a serial no lugar da câmera e do dedo e, se houver, uma segunda placa no papel do
celular (celular/). Cada rodada começa do zero (ZERAR: sem Wi-Fi e sem identidade), confere o que a placa, a tela e a
página do celular disseram em cada passo, e o fim traz um resumo.

    python roteiro.py --placa <porta> [--celular <porta>] --wifi ARQUIVO [--cenario celular] [--rodadas 5]
                      [--parear] [--telas] [--saida PASTA]

Cenários:
    celular           a segunda placa entra na rede da placa, abre a página, escolhe a rede e manda a senha
    serial            a rede vai pela serial da placa (DevUIWifi.join, o mesmo teste da página), sem celular
    senha-errada      primeiro a senha errada (a placa e a página dizem isso), depois a certa
    rede-inexistente  uma rede que não existe: "não respondeu" em 30 s, e a rede da placa continua no ar

--wifi: um arquivo com as linhas "ssid=..." e "senha=..." da rede de 2,4 GHz com internet (a senha nunca vai para a
tela nem para o log). --parear: depois do Wi-Fi, espera alguém parear a placa pelo link que o roteiro mostra (até 5
min) e confere a tela final. --telas: captura a tela da placa (PNG) nos passos principais (uns 30 s cada).
"""
import argparse
import os
import re
import sys
import time

from seriais import Porta, ler_wifi

AQUI = os.path.dirname(os.path.abspath(__file__))


class Rodada:
    def __init__(self, n, cenario):
        self.n, self.cenario = n, cenario
        self.marcos = {}  # nome -> t
        self.conferencias = []  # (ok, texto)
        self.notas = []

    def marco(self, nome, t):
        if t is not None and nome not in self.marcos:
            self.marcos[nome] = t

    def conferir(self, ok, texto):
        self.conferencias.append((bool(ok), texto))
        print(f"  [{'ok' if ok else 'FALHA'}] {texto}", flush=True)
        return ok

    @property
    def passou(self):
        return all(ok for ok, _ in self.conferencias)

    def dt(self, a, b):
        if a in self.marcos and b in self.marcos:
            return self.marcos[b] - self.marcos[a]
        return None


def capturar(placa, caminho):
    """A tela pela serial (o comando TELA): 320x240 em RGB565 hexadecimal, uma linha por linha de pixels."""
    from PIL import Image
    placa.eco_antes, placa.eco = placa.eco, False
    m = placa.marca()
    placa.mandar("TELA")
    r = placa.esperar(r"^TELA (\d+) (\d+)$", 10, desde=m)
    if not r:
        placa.eco = placa.eco_antes
        return False
    w, h = int(r[2].group(1)), int(r[2].group(2))
    fim = placa.esperar(r"^FIM$", 60, desde=m)
    placa.eco = placa.eco_antes
    if not fim:
        return False
    with placa.cond:
        linhas = [x for _, x in placa.linhas[m:]]
    i = linhas.index(r[1]) + 1
    fim_i = linhas.index("FIM", i)
    # só as linhas de pixels inteiras: uma linha que outra task imprimiu sem a trava do firmware (a do código de
    # pareamento, do DevUI.cpp) pode cair no meio de uma delas; a perdida vira uma cópia da anterior, e o roteiro avisa
    hexa = re.compile("^[0-9a-f]{%d}$" % (w * 4))
    linhas = [x for x in linhas[i:fim_i] if hexa.match(x)]
    if len(linhas) < h - 4:
        return False
    if len(linhas) < h:
        print(f"  tela: {h - len(linhas)} linha(s) de pixels perdida(s), repetida(s) da anterior", flush=True)
        linhas += [linhas[-1]] * (h - len(linhas))
    img = Image.new("RGB", (w, h))
    px = img.load()
    for y in range(h):
        linha = linhas[y]
        for x in range(w):
            v = int(linha[x * 4:x * 4 + 4], 16)
            px[x, y] = ((v >> 11) * 255 // 31, ((v >> 5) & 0x3F) * 255 // 63, (v & 0x1F) * 255 // 31)
    img.save(caminho)
    print(f"  tela: {caminho}", flush=True)
    return True


def tela_depois(placa, desde_t, padrao, timeout):
    """A primeira linha @tela que casa com `padrao` depois do instante `desde_t` (ou None em `timeout` s)."""
    fim = time.time() + timeout
    rx = re.compile(padrao)
    while time.time() < fim:
        for t, x, _ in placa.todas(r"^@tela "):
            if t >= desde_t and rx.search(x):
                return t, x
        time.sleep(0.2)
    return None


def tela_em(placa, t_alvo):
    """A última linha @tela até o instante `t_alvo`: o que a tela mostrava nele."""
    ultima = None
    for t, x, _ in placa.todas(r"^@tela "):
        if t <= t_alvo:
            ultima = (t, x)
    return ultima


def zerar(placa, cel, r):
    """A placa do zero: sem Wi-Fi guardado e com identidade nova, a rede dela aberta. Devolve (ap, senha da placa)."""
    if cel:
        cel.mandar("SAIR")
    m = placa.marca()
    placa.mandar("ZERAR")
    boot = placa.esperar(r"^@boot ", 20, desde=m)
    if not r.conferir(boot, "a placa reiniciou do zero (ZERAR)"):
        return None
    m = placa.marca()
    ap = placa.esperar(r"^@ap ssid=(\S+) senha=(\S+)", 30, desde=m)
    if not r.conferir(ap, "a rede da placa abriu sozinha (sem rede guardada)"):
        return None
    r.marco("ap_aberta", ap[0])
    tq = tela_depois(placa, ap[0] - 0.5, r"qr=wifi .*passo=1", 5)
    r.conferir(tq, "a tela mostra o QR de Wi-Fi e o passo 1")
    return ap[2].group(1), ap[2].group(2)


def escolher_pelo_celular(cel, placa, r, ap, ap_senha, ssid, senha, na_lista=True):
    cel.mandar(f"ENTRAR {ap} {ap_senha}", mostrar=f"ENTRAR {ap} <senha da placa>")
    e = cel.esperar(r"@cel wifi conectado", 40)
    if not r.conferir(e, "o celular entrou na rede da placa"):
        return None
    r.marco("celular_entrou", e[0])
    m = cel.marca()
    cel.mandar("PORTAL")
    p = cel.esperar(r"@cel portal (\d+) location=(\S*)", 15, desde=m)
    r.conferir(p and p[2].group(1) == "302" and "192.168.4.1" in p[2].group(2),
               "o teste de conectividade do celular cai na página da placa (302)")
    m = cel.marca()
    cel.mandar("REDES")
    red = cel.esperar(r"api/redes 200 .*\"redes\":\[(.*)\]", 20, desde=m)
    if na_lista:
        r.conferir(red and ssid.replace('"', '\\"') in red[1], "a lista de redes da página traz a rede escolhida")
    else:
        r.conferir(red, "a página listou as redes")
    m = cel.marca()
    cel.mandar(f"SSID={ssid}")
    time.sleep(0.3)
    cel.mandar(f"SENHA={senha}")
    post = cel.esperar(r"api/conectar (\d+) ", 15, desde=m)
    r.conferir(post and post[2].group(1) == "202", "a página aceitou a rede (202)")
    r.marco("escolheu", post[0] if post else None)
    return m


def escolher_pela_serial(placa, r, ssid, senha):
    m = placa.marca()
    placa.mandar(f"SSID={ssid}")
    time.sleep(0.3)
    placa.mandar(f"SENHA={senha}")
    j = placa.esperar(r"@cmd join (\S+)", 5, desde=m)
    r.conferir(j and j[2].group(1) == "ESP_OK", "a placa aceitou a rede pela serial (DevUIWifi.join)")
    r.marco("escolheu", j[0] if j else None)


def acompanhar_wifi(placa, cel, r, mp, mc, espera_ok=True, limite=150):
    """Do TRYING ao fim do Wi-Fi: os eventos da placa, o que a tela disse em cada um e o que a página disse."""
    fim = time.time() + limite
    final = None
    while time.time() < fim:
        ev = placa.todas(r"^@wifi (TRYING|CONNECTED|JOINED|NO_INTERNET|WRONG_PASSWORD|NO_ANSWER|CLOSED) ", mp)
        for t, x, m in ev:
            r.marco(m.group(1).lower(), t)
        if "joined" in r.marcos and "closed" in r.marcos:
            final = "joined"
            break
        if not espera_ok and ("wrong_password" in r.marcos or "no_answer" in r.marcos):
            final = "falha_esperada"
            break
        time.sleep(0.3)
    if cel:
        for t, x, m in cel.todas(r'^@estado .*"estado":"(\w+)".*?"passo":(\d)', mc):
            nome = f"pag_{m.group(1)}" + (f"{m.group(2)}" if m.group(1) == "tentando" else "")
            r.marco(nome, t)
    return final


def conferir_wifi_ok(placa, cel, r):
    mk = r.marcos
    r.conferir("trying" in mk, "a placa testou a rede escolhida (TRYING)")
    r.conferir("connected" in mk, "a placa entrou na rede (CONNECTED: IP)")
    r.conferir("joined" in mk, "a nuvem respondeu (JOINED)")
    r.conferir("no_internet" not in mk, "sem \"sem internet\" no caminho")
    if "trying" in mk:
        t = tela_depois(placa, mk["trying"] - 0.2, r'aviso="Testando ', 3)
        r.conferir(t, "a tela disse \"Testando <rede>...\" no TRYING")
    if "connected" in mk:
        t = tela_depois(placa, mk["connected"] - 0.2, r'aviso="Wi-Fi ok: conectando ao ThingFace', 3)
        r.conferir(t, "a tela saiu do \"Testando\" no CONNECTED (\"Wi-Fi ok: conectando ao ThingFace...\")")
    if "joined" in mk:
        t = tela_depois(placa, mk["joined"] - 1, r"qr=link .*passo=2", 5)
        r.conferir(t, "no JOINED a tela passou ao cadastro (QR do link, passo 2) sem esperar a rede da placa fechar")
    # dois caminhos: com memória, a rede da placa fica até o "Pronto" da página e fecha 10 s depois do JOINED; sem
    # memória para a nuvem ao lado dela, a página diz "na_rede" e ela fecha antes da nuvem (CLOSED antes do JOINED)
    entregue = "closed" in mk and "joined" in mk and mk["closed"] < mk["joined"]
    if entregue:
        r.notas.append("a rede da placa fechou antes da nuvem (sem memória para as duas)")
        r.conferir("connected" in mk and mk["closed"] >= mk["connected"], "fechou depois do IP (CONNECTED)")
        t = tela_depois(placa, mk["closed"] - 0.2, r'aviso="(Wi-Fi ok: conectando ao ThingFace|Conectando ao ThingFace)', 3)
        r.conferir(t, "com a rede da placa fechada, a tela segue em \"conectando ao ThingFace\"")
    elif "closed" in mk and "joined" in mk:
        r.conferir(0 <= mk["closed"] - mk["joined"] <= 13, "a rede da placa fechou uns 10 s depois do JOINED")
    if cel:
        if entregue:
            r.conferir("pag_na_rede" in mk, "a página disse que a placa está na rede (\"na_rede\") antes de ela fechar")
        else:
            r.conferir("pag_pronto" in mk, "a página do celular chegou a \"pronto\"")
        r.conferir("pag_sem_internet" not in mk, "a página não disse \"sem internet\"")
        r.conferir("pag_tentando3" in mk or "pag_pronto" in mk or "pag_na_rede" in mk,
                   "a página mostrou o passo 3 (\"Conectando ao ThingFace\")")


def tls(placa, desde, r):
    erros = placa.todas(r"mbedtls_ssl_handshake returned (-0x[0-9a-fA-F]+)", desde)
    semraiz = placa.todas(r"sem raízes, o handshake falha", desde)
    if erros:
        r.notas.append("handshakes que falharam: " + ", ".join(m.group(1) for _, _, m in erros))
    if semraiz:
        r.notas.append(f"TLS sem raízes (tentativa que não era a atual): {len(semraiz)}")
    heap = [int(m.group(1)) for _, _, m in placa.todas(r"@heap .*min8=(\d+)", desde)]
    if heap:
        r.notas.append(f"RAM de 8 bits, o mínimo desde o boot: {min(heap)} B")
    ip = placa.todas(r"na rede escolhida; heap livre (\d+) B \(maior bloco (\d+) B\)", desde)
    if ip:
        r.notas.append(f"no IP: {ip[-1][2].group(1)} B livres de 8 bits, maior bloco {ip[-1][2].group(2)} B")
    return erros


def parear(placa, r, link_rx, prazo=300):
    par = placa.todas(r"^@par codigo=(\S+) link=(\S+)")
    if not r.conferir(par, "a placa recebeu o código de pareamento"):
        return
    t, _, m = par[-1]
    print(f"\n  >>> PAREAR AGORA: {m.group(2)}  (código {m.group(1)}; até {prazo // 60} min)\n", flush=True)
    d = placa.esperar(r"^@dono sim", prazo)
    if not r.conferir(d, "a placa foi pareada (@dono sim)"):
        return
    r.marco("pareada", d[0])
    t2 = tela_depois(placa, d[0] - 0.5, r'cartao="" .*pronta="PRONTA" passo=0 online=1', 5)
    r.conferir(t2, "a tela final: PRONTA, sem passos, online")


def rodada(args, n, placa, cel, ssid, senha):
    r = Rodada(n, args.cenario)
    print(f"\n=== rodada {n}: {args.cenario}", flush=True)
    m0 = placa.marca()
    ap = zerar(placa, cel, r)
    if not ap:
        return r
    if args.telas:
        capturar(placa, os.path.join(args.saida, f"r{n:02d}-1-wifi.png"))
    mp = placa.marca()
    mc = cel.marca() if cel else 0
    if args.cenario == "celular":
        if escolher_pelo_celular(cel, placa, r, ap[0], ap[1], ssid, senha) is None:
            return r
        acompanhar_wifi(placa, cel, r, mp, mc)
        conferir_wifi_ok(placa, cel, r)
    elif args.cenario == "serial":
        escolher_pela_serial(placa, r, ssid, senha)
        acompanhar_wifi(placa, None, r, mp, 0)
        conferir_wifi_ok(placa, None, r)
    elif args.cenario == "senha-errada":
        errada = "senha-errada-" + str(n)
        if cel:
            if escolher_pelo_celular(cel, placa, r, ap[0], ap[1], ssid, errada) is None:
                return r
        else:
            escolher_pela_serial(placa, r, ssid, errada)
        acompanhar_wifi(placa, cel, r, mp, mc, espera_ok=False, limite=60)
        r.conferir("wrong_password" in r.marcos, "a placa disse senha errada (WRONG_PASSWORD)")
        if "wrong_password" in r.marcos:
            r.conferir(tela_depois(placa, r.marcos["wrong_password"] - 0.2, r'aviso="Senha errada em ', 3),
                       "a tela disse \"Senha errada em <rede>\"")
            dt = r.dt("trying", "wrong_password")
            r.conferir(dt is not None and dt <= 32, f"a senha errada foi dita dentro do prazo do teste, 30 s ({dt:.1f} s)"
                       if dt is not None else "a senha errada foi dita dentro do prazo do teste, 30 s")
        if cel:
            time.sleep(4)
            r.conferir(cel.todas(r'^@estado .*"estado":"senha"', mc), "a página disse senha errada")
        # e agora a certa, como quem corrige a senha na página
        r.marcos.clear()
        mp = placa.marca()
        mc = cel.marca() if cel else 0
        if cel:
            cel.mandar(f"SSID={ssid}")
            time.sleep(0.3)
            cel.mandar(f"SENHA={senha}")
        else:
            escolher_pela_serial(placa, r, ssid, senha)
        acompanhar_wifi(placa, cel, r, mp, mc)
        conferir_wifi_ok(placa, cel, r)
    elif args.cenario == "rede-inexistente":
        nome = "rede-que-nao-existe-" + str(n)
        if cel:
            if escolher_pelo_celular(cel, placa, r, ap[0], ap[1], nome, "12345678", na_lista=False) is None:
                return r
        else:
            escolher_pela_serial(placa, r, nome, "12345678")
        acompanhar_wifi(placa, cel, r, mp, mc, espera_ok=False, limite=60)
        r.conferir("no_answer" in r.marcos, "a placa disse que a rede não respondeu (NO_ANSWER)")
        if "no_answer" in r.marcos:
            dt = r.dt("trying", "no_answer")
            r.conferir(dt is not None and 25 <= dt <= 40, f"em uns 30 s (foram {dt:.1f} s)" if dt else "em uns 30 s")
            r.conferir(tela_depois(placa, r.marcos["no_answer"] - 0.2, r'nao respondeu', 3),
                       "a tela disse \"<rede> nao respondeu\"")
        time.sleep(3)
        r.conferir(not placa.todas(r"^@wifi CLOSED", mp), "a rede da placa continua no ar")
    if args.telas and "joined" in r.marcos:
        capturar(placa, os.path.join(args.saida, f"r{n:02d}-2-cadastro.png"))
    if args.parear and "joined" in r.marcos:
        parear(placa, r, None)
        if args.telas and "pareada" in r.marcos:
            capturar(placa, os.path.join(args.saida, f"r{n:02d}-3-pronta.png"))
    tls(placa, m0, r)
    return r


def resumo(rodadas):
    print("\n=== resumo")
    cols = [("trying", "connected", "testar→IP"), ("connected", "joined", "IP→nuvem"), ("escolheu", "pag_pronto", "página: escolha→pronto")]
    for r in rodadas:
        tempos = "  ".join(f"{nome} {r.dt(a, b):.1f} s" for a, b, nome in cols if r.dt(a, b) is not None)
        falhas = [t for ok, t in r.conferencias if not ok]
        print(f"rodada {r.n:2d} {r.cenario:16} {'PASSOU' if r.passou else 'FALHOU'}  {tempos}")
        for f in falhas:
            print(f"           FALHA: {f}")
        for nota in r.notas:
            print(f"           {nota}")
    ok = sum(r.passou for r in rodadas)
    print(f"\n{ok} de {len(rodadas)} rodadas passaram")
    return ok == len(rodadas)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--placa", required=True, help="a porta da placa com tela (o firmware/ deste roteiro)")
    p.add_argument("--celular", help="a porta da placa que faz o papel do celular (o celular/ deste roteiro)")
    p.add_argument("--wifi", required=True, help="arquivo com ssid= e senha= da rede de 2,4 GHz com internet")
    p.add_argument("--cenario", default="celular",
                   choices=["celular", "serial", "senha-errada", "rede-inexistente"])
    p.add_argument("--rodadas", type=int, default=1)
    p.add_argument("--parear", action="store_true")
    p.add_argument("--telas", action="store_true")
    p.add_argument("--saida", default=os.path.join(AQUI, "saida"))
    p.add_argument("--eco", action="store_true", help="mostra todas as linhas das seriais na tela também")
    a = p.parse_args()
    if a.cenario == "celular" and not a.celular:
        p.error("o cenário celular pede --celular")
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ssid, senha = ler_wifi(a.wifi)
    os.makedirs(a.saida, exist_ok=True)
    carimbo = time.strftime("%Y%m%d-%H%M%S")
    log = open(os.path.join(a.saida, f"{carimbo}-{a.cenario}.log"), "w", encoding="utf-8")
    t0 = time.time()
    placa = Porta(a.placa, "placa", log, t0, eco=a.eco, segredos=[senha])
    cel = Porta(a.celular, "cel", log, t0, eco=a.eco, segredos=[senha]) if a.celular else None
    print(f"log: {log.name}")
    rodadas = []
    try:
        for n in range(1, a.rodadas + 1):
            rodadas.append(rodada(a, n, placa, cel, ssid, senha))
    finally:
        if cel:
            cel.mandar("SAIR")
            time.sleep(0.3)
            cel.fechar()
        placa.fechar()
    sys.exit(0 if resumo(rodadas) else 1)


if __name__ == "__main__":
    main()
