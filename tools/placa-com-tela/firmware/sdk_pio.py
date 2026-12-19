# Pre-script do firmware do tools/placa-com-tela, rodado pelo `pio run` antes de compilar:
#   1. a biblioteca ThingFace em .pio/sdk/lib/ThingFace, empacotada DESTE checkout pelo tools/pack_arduino.py (o que
#      se testa é o SDK da árvore, com as mudanças ainda não publicadas);
#   2. a página web/ em .pio/sdk/devui_bundle.h, pelo `devui pack`;
#   3. VERSAO_FIRMWARE (custom_versao) e, com a variável PLACA_TELA_PROJECT_KEY, NUVEM_PROJECT_KEY: a placa como a de
#      um produto (sem página embutida), como num produto de verdade.
# Tudo o que se escreve fica em .pio, que o git ignora.
import os
import re
import subprocess
import sys

Import("env")  # noqa: F821 (SCons)

PROJETO = env.subst("$PROJECT_DIR")  # noqa: F821
SDK = os.path.normpath(os.path.join(PROJETO, "..", "..", ".."))
SAIDA = os.path.join(PROJETO, ".pio", "sdk")
LIB = os.path.join(SAIDA, "lib")
BUNDLE = os.path.join(SAIDA, "devui_bundle.h")
versao = env.GetProjectOption("custom_versao", "1.0.0")  # noqa: F821


def rodar(args):
    print("sdk_pio: " + " ".join(os.path.basename(a) if i == 0 else a for i, a in enumerate(args)))
    r = subprocess.run([sys.executable, "-B"] + args)
    if r.returncode != 0:
        sys.stderr.write(f"sdk_pio: {os.path.basename(args[0])} saiu com {r.returncode}\n")
        env.Exit(1)  # noqa: F821


os.makedirs(LIB, exist_ok=True)
rodar([os.path.join(SDK, "tools", "pack_arduino.py"), LIB])
env.Append(CPPPATH=[SAIDA])  # noqa: F821
env.Append(CPPDEFINES=[("VERSAO_FIRMWARE", env.StringifyMacro(versao))])  # noqa: F821
chave = os.environ.get("PLACA_TELA_PROJECT_KEY", "").strip()
if os.path.isfile(BUNDLE):
    os.remove(BUNDLE)
if chave:
    if not re.fullmatch(r"pk_[a-z0-9]{10,64}", chave):
        sys.stderr.write("sdk_pio: PLACA_TELA_PROJECT_KEY não parece um project_key (pk_...)\n")
        env.Exit(1)  # noqa: F821
    env.Append(CPPDEFINES=[("NUVEM_PROJECT_KEY", env.StringifyMacro(chave))])  # noqa: F821
    print(f"sdk_pio: placa do produto {chave}: sem página embutida")
else:
    rodar([os.path.join(SDK, "tools", "devui.py"), "pack", os.path.join(PROJETO, "web"), "--arduino", BUNDLE,
           "--version", versao, "--target", "esp32"])
    env.Append(CPPDEFINES=[("PAGINA_EMBUTIDA", 1)])  # noqa: F821
