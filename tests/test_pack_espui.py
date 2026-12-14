#!/usr/bin/env python3
"""Tests of tools/pack_espui.py (F2 T16.2): the ThingFace adapter for ESPUI as an Arduino library. The package of the
repository passes, and its generated header carries the front of web/ as the bundle holds it (the bridge before
ESPUI's controls.js, ESPUI's socket named devui-ws, no absolute path out of /_devui/) under the adapter's own names;
the control's package has no bridge; web/js/controls.js stays ESPUI's file. Each check is seen failing on a copy with
the fault it exists for: the front packed without the rewrite (ESPUI's "/ws" back), a rewrite that no longer matches
ESPUI's file, an inline event handler, the bridge after controls.js or out of index.html, the bridge without the
socket's name, an inline script, an absolute path the cloud refuses, a GNU licence in the bundle or in the package,
ESPUI's LICENSE not whole, a file derived from ESPUI without its MIT line, one of the adapter's without its Apache
line.

    python tests/test_pack_espui.py"""

import os
import re
import shutil
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui_pack  # noqa: E402
import pack_espui  # noqa: E402

WEB = os.path.join(ROOT, "adapters", "espui", "web")
NAME = pack_espui.SOCKET_NAME
# a GNU licence's SPDX line, built here so this file never carries one (tools/check_licenses.py reads it)
GNU_SPDX = "SPDX-License-Identifier: " + "G" + "PL-3.0-only"
failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


def reproves(problems, what, *needles):
    hit = [p for p in problems if all(n in p for n in needles)]
    check(len(hit) > 0, f"reprova: {what} ({hit[0] if hit else 'nada acusado: ' + repr(problems[:2])})")


with tempfile.TemporaryDirectory() as tmp:
    dest = pack_espui.pack(tmp)
    check(pack_espui.package_problems(dest) == [], "o pacote do repositório passa em todas as conferências")
    with open(os.path.join(dest, "src", pack_espui.HEADER), encoding="ascii") as f:
        header = f.read()
    check("ESPUI_DEVUI_BUNDLE" in header and not re.search(r"\bdevui_bundle_data\b|\bDEVUI_BUNDLE\b", header),
          "o cabeçalho gerado usa os nomes do adaptador, não os do devui_bundle.h de um sketch")
    files = pack_espui.bundle_files(dest)
    index = files.get("index.html", b"").decode()
    check("js/thingface-ws.js" in files and index.find("js/thingface-ws.js") < index.find("js/controls.js"),
          "o bundle traz a ponte, carregada antes do controls.js do ESPUI")
    check(set(files) == {os.path.relpath(os.path.join(d, n), WEB).replace(os.sep, "/")
                         for d, _, ns in os.walk(WEB) for n in ns} | {pack_espui.NOTICE_IN_BUNDLE},
          "o bundle tem os arquivos de web/ e o NOTICE.txt, e só eles")
    absolute = [r for r in (pack_espui.absolute_ref(p, raw) for p, raw in sorted(files.items())
                            if p.rsplit(".", 1)[-1] in ("html", "css", "js")) if r]
    check(absolute == [], f"nenhum caminho absoluto fora de /_devui/ no bundle gerado (a regra do servidor) {absolute}")
    controls = files["js/controls.js"].decode()
    check(controls.count(f'"{NAME}")') == 2 and '"/ws"' not in controls and '"/"+"ws"' not in controls,
          f"no bundle, o socket do ESPUI é o nome {NAME!r} nos dois new WebSocket, sem caminho e sem concatenação")
    with open(os.path.join(WEB, "js", "controls.js"), encoding="utf-8") as f:
        source = f.read()
    check(source.count('+"/ws")') == 2 and NAME not in source.split("\n", 1)[1],
          "web/js/controls.js segue o arquivo do ESPUI (o \"/ws\" dele; a troca é só no bundle)")
    check(f'"{NAME}"' in files["js/thingface-ws.js"].decode(), "a ponte do bundle reconhece o mesmo nome")
    for ex in os.listdir(os.path.join(dest, "examples")):
        check(os.path.isfile(os.path.join(dest, "examples", ex, "partitions.csv")),
              f"examples/{ex} leva a tabela do SDK")
    check(not os.path.exists(os.path.join(tmp, "web-sem-ponte")) and sorted(os.listdir(tmp)) == [pack_espui.NAME],
          "o pacote não deixa pasta de trabalho ao lado da biblioteca (o .pio/devui/lib do PlatformIO)")

    ctl = pack_espui.pack(os.path.join(tmp, "ctl"), control=True)
    cfiles = pack_espui.bundle_files(ctl)
    check("js/thingface-ws.js" not in cfiles and "<script src=js/thingface-ws.js>" not in cfiles["index.html"].decode()
          and "js/controls.js" in cfiles, "o controle (--controle-sem-ponte) é o mesmo front sem a ponte")
    check(pack_espui.package_problems(ctl, control=True) == [], "o pacote do controle passa nas conferências dele")
    reproves(pack_espui.package_problems(ctl), "o pacote sem a ponte conferido como pacote de verdade", "ponte")

    # the control of the rewrite: the front packed as web/ keeps it, with ESPUI's "/ws"; devui_pack refuses it at once,
    # with the server's message, and package_problems (packed without that check) finds it again in the bundle
    saved = pack_espui.FRONT_REWRITES
    pack_espui.FRONT_REWRITES = []
    try:
        try:
            pack_espui.pack(os.path.join(tmp, "sem-troca-recusa"))
            check(False, "reprova: o front sem a troca empacotado (devui_pack não recusou o \"/ws\")")
        except devui_pack.PackError as e:
            check(str(e).startswith("caminho absoluto fora de /_devui/: js/controls.js:") and str(e).endswith(": /ws"),
                  f"reprova: o front sem a troca, recusado pelo devui_pack ({e})")
        raw = pack_espui.pack(os.path.join(tmp, "sem-troca"), check_absolute=False)
    finally:
        pack_espui.FRONT_REWRITES = saved
    reproves(pack_espui.package_problems(raw), "o front sem a troca, com o \"/ws\" do ESPUI de volta (a nuvem recusa)",
             "caminho absoluto", "js/controls.js:", ": /ws")
    reproves(pack_espui.package_problems(raw), "o front sem a troca: o socket sem o nome da ponte", NAME)
    try:
        pack_espui.stage_front(WEB, os.path.join(tmp, "troca-velha"),
                               rewrites=[("js/controls.js", 'port+"/"+"ws")', 'port+"x")')])
        check(False, "reprova: uma troca que não acha o texto do ESPUI (nada acusado)")
    except RuntimeError as e:
        check("aparece 0 vez" in str(e), f"reprova: uma troca que não acha o texto do ESPUI ({e})")

    def broken(path, old, new, what, *needles):
        f = dict(files)
        s = f[path].decode("utf-8")
        assert old in s, (path, old)
        f[path] = s.replace(old, new).encode("utf-8")
        reproves(pack_espui.front_problems(f), what, *needles)

    check(pack_espui.front_problems(files) == [], "o front do bundle passa")
    broken("index.html", "</head> <body>", "</head> <body onload=start()>", "um atributo de evento no index.html")
    broken("index.html", "<script src=js/thingface-ws.js></script>", "", "o index.html sem a ponte")
    broken("index.html", "</head>", "<script>start()</script></head>", "um script embutido")
    broken("index.html", "href=css/style.css", "href=/css/style.css",
           "um caminho absoluto no index.html (a nuvem recusa o upload)", "/css/style.css")
    broken("js/controls.js", f'port+"{NAME}")', 'port+"/ws")',
           "o caminho do socket do ESPUI entre aspas no controls.js (a nuvem recusa o upload)", "caminho absoluto",
           ": /ws")
    broken("js/thingface-ws.js", f'"{NAME}"', '"devui-sock"', "a ponte sem o nome do socket do bundle", NAME)
    broken("js/graph.js", "*/", "*/\n/* " + GNU_SPDX + " */", "uma licença GNU num arquivo do bundle", "licença GNU")
    check(files.get(pack_espui.NOTICE_IN_BUNDLE, b"").startswith(b"ThingFace adapter for ESPUI")
          and b"Zepto.js 1.2.0" in files[pack_espui.NOTICE_IN_BUNDLE],
          "o bundle leva o NOTICE do adaptador inteiro (DP51)")
    broken(pack_espui.NOTICE_IN_BUNDLE, "Zepto.js 1.2.0", "Zepto.js", "o NOTICE.txt do bundle diferente do NOTICE",
           "NOTICE.txt")
    gone = dict(files)
    del gone[pack_espui.NOTICE_IN_BUNDLE]
    reproves(pack_espui.front_problems(gone), "o bundle sem o NOTICE.txt", "NOTICE.txt")
    order = dict(files)
    tag = "<script src=js/thingface-ws.js></script>"
    order["index.html"] = index.replace(tag, "", 1).replace("</head>", tag + "</head>", 1).encode()
    reproves(pack_espui.front_problems(order), "a ponte depois do controls.js", "antes do controls.js")

    lic = os.path.join(dest, "third_party", "espui", "LICENSE")
    with open(lic, "rb") as f:
        whole = f.read()
    with open(lic, "wb") as f:
        f.write(whole.rsplit(b"\n", 3)[0] + b"\n")  # the end of the MIT text out
    reproves(pack_espui.package_problems(dest), "o LICENSE do ESPUI sem o fim do texto MIT", "third_party/espui/LICENSE")
    with open(lic, "wb") as f:
        f.write(whole)
    planted = os.path.join(dest, "src", "planted.h")
    with open(planted, "w", encoding="utf-8") as f:
        f.write("/* " + GNU_SPDX + " */\n")
    reproves(pack_espui.package_problems(dest), "um arquivo GNU dentro do pacote", "pacote: src/planted.h")
    os.remove(planted)
    check(pack_espui.package_problems(dest) == [], "o pacote volta a passar sem as falhas plantadas")

    src = os.path.join(tmp, "src")
    shutil.copytree(os.path.join(ROOT, "adapters", "espui", "src"), src)
    check(pack_espui.spdx_problems(src) == [], "o src/ do repositório tem os SPDX")
    for name, old, what in [("ESPUI.cpp", "SPDX-License-Identifier: MIT", "um arquivo do ESPUI sem o SPDX MIT"),
                            ("ThingFaceESPUI.h", "SPDX-License-Identifier: Apache-2.0",
                             "um arquivo do adaptador sem o SPDX Apache-2.0")]:
        p = os.path.join(src, name)
        with open(p, encoding="utf-8") as h:
            s = h.read()
        with open(p, "w", encoding="utf-8") as h:
            h.write(s.replace(old, "SPDX-License-Identifier: X"))
        check(any(name in x for x in pack_espui.spdx_problems(src)), f"reprova: {what}")
        with open(p, "w", encoding="utf-8") as h:
            h.write(s)

    check(pack_espui.absolute_ref("a.js", b'x="/_devui/v1.js"') is None
          and pack_espui.absolute_ref("a.css", b"url( /i.png)") == "a.css:1: /i.png"
          and pack_espui.absolute_ref("a.html", b"<a\nhref=/x>") == "a.html:2: /x"
          and pack_espui.absolute_ref("a.js", b'"ws://h:"+port+"/ws"') == "a.js:1: /ws"
          and pack_espui.absolute_ref("a.js", b'"ws://h:"+port+"' + NAME.encode() + b'"') is None,
          "a regra de caminho absoluto: /_devui/ passa; url(, href= e aspas reprovam (o \"/ws\" também); o nome passa")

if failures:
    print(f"{failures} falha(s)")
    sys.exit(1)
print("pack_espui: tudo ok")
