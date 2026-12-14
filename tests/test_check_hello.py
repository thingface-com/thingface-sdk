#!/usr/bin/env python3
"""Tests of tools/check_hello.py (F2 T11.1): the hello worlds against the text of scope §6.3. On a scope of its own (the
real one is in the private hub, absent from the SDK's CI): the copies pass; a byte changed either way, a snippet not
right after its paragraph, the marks of hello.c missing, and the scope missing are each seen failing."""

import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "check_hello.py")

C = """static void on_msg(const devui_msg_t *m, void *ctx) {
    devui_send(m->session, m->data, m->len, m->flags & DEVUI_TEXT);   /* eco */
}
"""
CPP = """#include <DevUI.h>
void setup() {
  DevUI.begin(DEVUI_BUNDLE);   // 1º boot
}
"""
SCOPE = f"""# Escopo

### 6.2 Núcleo

```cpp
int not_this_one;
```

### 6.3 API pública

```c
devui_err_t devui_start(const devui_config_t *cfg);
```

Olá mundo no ESP-IDF (F1), com `devui_add_bundle(web)`:

```c
{C}```

No Arduino (F2), com o `.h` gerado:

```cpp
{CPP}```

### 6.4 Transporte
"""
HELLO_C = "#include \"devui.h\"\n\n/* ---- scope §6.3 ---- */\n" + C + "/* ---- end ---- */\n"

failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def run(d, scope=SCOPE, hello=HELLO_C, ino=CPP, *extra):
    s, c, a = os.path.join(d, "scope.md"), os.path.join(d, "hello.c"), os.path.join(d, "Hello.ino")
    write(s, scope)
    write(c, hello)
    write(a, ino)
    r = subprocess.run([sys.executable, TOOL, "--scope", s, "--idf", c, "--arduino", a, *extra], capture_output=True,
                       text=True, encoding="utf-8", errors="replace", env=dict(os.environ, PYTHONIOENCODING="utf-8"))
    return r.returncode, r.stdout + r.stderr


def main():
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    d = tempfile.mkdtemp(prefix="devui-hello-")
    try:
        rc, log = run(d)
        check(rc == 0 and log.count("ok      ") == 2, "as cópias tal qual passam")
        rc, log = run(d, ino=CPP.replace("1º", "1o"))
        check(rc == 1 and "FALHOU" in log and "-  DevUI.begin(DEVUI_BUNDLE);   // 1º boot" in log,
              "um caractere mudado no .ino reprova, com o diff")
        rc, log = run(d, ino=CPP + "\n")
        check(rc == 1 and "FALHOU" in log, "uma linha a mais no fim do .ino reprova")
        rc, log = run(d, hello=HELLO_C.replace("/* eco */", "/* echo */"))
        check(rc == 1 and "hello.c: diferente do" in log, "um comentário mudado no trecho do hello.c reprova")
        rc, log = run(d, hello=HELLO_C.replace("#include \"devui.h\"", "#include \"devui.h\"\n#include <stdio.h>"))
        check(rc == 0, "o que vem acima das marcas é do arquivo")
        rc, log = run(d, scope=SCOPE.replace("DevUI.begin(DEVUI_BUNDLE);", "DevUI.begin(DEVUI_BUNDLE, 1);"))
        check(rc == 1 and "Hello.ino: diferente do" in log, "o escopo mudado sem o exemplo reprova")
        rc, log = run(d, hello=HELLO_C.replace("/* ---- end ---- */\n", ""))
        check(rc == 2, "hello.c sem a marca do fim: erro de uso (2)")
        rc, log = run(d, hello=HELLO_C.replace("/* ---- scope §6.3 ---- */\n", "/* ---- scope §6.3 ---- */\n" * 2))
        check(rc == 2 and "se repetem" in log, "hello.c com a marca do começo repetida: erro (2), não diferença")
        rc, log = run(d, hello=HELLO_C + "/* ---- end ---- */\n")
        check(rc == 2 and "se repetem" in log, "hello.c com a marca do fim repetida: erro (2)")
        rc, log = run(d, scope=SCOPE.replace("com o `.h` gerado:\n\n", "com o `.h` gerado:\n\noutro parágrafo\n\n"))
        check(rc == 2, "o bloco tem de vir logo depois do parágrafo dele")
        rc, log = run(d, scope=SCOPE.replace("### 6.3 API pública", "### 6.3 Outra coisa"))
        check(rc == 2, "sem a seção 6.3: erro (2)")
        r = subprocess.run([sys.executable, TOOL, "--scope", os.path.join(d, "nao-existe.md"), "--skip-without-scope"],
                           capture_output=True, text=True)
        check(r.returncode == 77, "sem o escopo e com --skip-without-scope: pulado (77)")
        r = subprocess.run([sys.executable, TOOL, "--scope", os.path.join(d, "nao-existe.md")], capture_output=True,
                           text=True)
        check(r.returncode == 2, "sem o escopo: erro (2)")
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print("tudo certo" if failures == 0 else f"{failures} falhas")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
