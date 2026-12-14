#!/usr/bin/env python3
"""Tests of tools/bump_version.py and tools/check_version.py (P86 of 11/11/2026), in a temporary git repository with
the files of the version (devui_version.h, every place of check_version.PLACES, the two headers of the Rust binding's
mark and two changelogs of the structure, pt and en) and the two scripts, run there as whoever raises the number runs
them. Each refusal and each check is seen failing on the case it exists for:

- MINOR and PATCH write every place (git diff), the changelog titles and the binding's mark, and the check passes;
- 1.0.0, going back and staying are refused, and nothing is written; --release-1.0 gives the 1.0.0;
- raising without entries in "Ainda sem versão" is refused; a sys.rs behind the headers is refused;
- each place of PLACES left behind fails check_version (one by one); MAJOR 1 fails;
- an entry without a version on the number of a version already in the changelog fails; a title missing, out of
  order or only in one language fails.

    python tests/test_bump_version.py"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import bump_version  # noqa: E402
import check_version as cv  # noqa: E402

NL = chr(10)
failures = 0

PT = NL.join([
    "# O que mudou", "",
    "Abertura.", "",
    "## Ainda sem versão", "",
    "- **Algo novo** (11/11): o texto.", "",
    "## Antes do 0.1.0 (sem número, 0.0.0)", "",
    "### Desde 26/10/2026, ainda no protocolo 1.2", "",
    "- **Algo de antes** (26/10).", ""])
EN = NL.join([
    "<!-- pt-BR: 0000000000000000 -->",
    "# What changed", "",
    "Opening.", "",
    "## Not versioned yet", "",
    "- **Something new** (11/11): the text.", "",
    "## Before 0.1.0 (no number, 0.0.0)", "",
    "### Since 26/10/2026, still on protocol 1.2", "",
    "- **Something from before** (26/10).", ""])


def check(cond, what):
    global failures
    if not cond:
        failures += 1
        print("FALHOU:", what)


def git(repo, *args):
    return subprocess.run(["git", "-C", repo, *args], capture_output=True, text=True, check=True).stdout


def write(repo, path, text):
    with open(os.path.join(repo, path), "w", encoding="utf-8", newline="") as f:
        f.write(text)


def read(repo, path):
    with open(os.path.join(repo, path), encoding="utf-8", newline="") as f:
        return f.read()


def run(repo, *args):
    """The script of the temporary repository, as a command: (exit code, output)."""
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    r = subprocess.run([sys.executable, *args], cwd=repo, capture_output=True, text=True, encoding="utf-8", env=env)
    return r.returncode, r.stdout + r.stderr


def bump(repo, *args):
    return run(repo, os.path.join("tools", "bump_version.py"), *args)


def checked(repo):
    return run(repo, os.path.join("tools", "check_version.py"))


def set_all(repo, v):
    """Every place at the number v, as an old repository would have it (straight, without the bump's refusals)."""
    h = read(repo, cv.VERSION_H)
    for p, n in zip(cv.PARTS, v):
        h = re.sub(rf"^(#define DEVUI_VERSION_{p} )\d+$", rf"\g<1>{n}", h, flags=re.M)
    write(repo, cv.VERSION_H, h)
    for path, pattern, part in cv.PLACES:
        write(repo, path, bump_version.sub_once(read(repo, path), pattern,
                                                cv.text_of(v) if part is None else str(v[part]), path))
    for sys_path, headers in cv.BINDINGS:
        fp = cv.headers_fingerprint(repo, headers)
        s = read(repo, sys_path)
        s = bump_version.sub_once(s, r"^// devui-binding-mark: sdk=\S+ headers=([0-9a-f]{64})$", fp, sys_path)
        s = bump_version.sub_once(s, r'^pub const DEVUI_BINDING_HEADERS_SHA256: &str = "([0-9a-f]{64})";$', fp,
                                  sys_path)
        write(repo, sys_path, s)


def make_repo(tmp):
    """The temporary repository: the files of the version, from this SDK, at 0.0.0, and the two changelogs above."""
    repo = os.path.join(tmp, "sdk")
    files = {cv.VERSION_H, *(h for _s, hs in cv.BINDINGS for h in hs), *(p for p, _r, _k in cv.PLACES),
             "tools/check_version.py", "tools/bump_version.py"}
    for f in files:
        os.makedirs(os.path.dirname(os.path.join(repo, f)), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, f), os.path.join(repo, f))
    # the history from 0.0.0 to the launch: the repository before it, MAX_MAJOR 0 (this SDK's is 1 since 19/11/2026)
    ck = os.path.join(repo, "tools", "check_version.py")
    with open(ck, encoding="utf-8") as fh:
        text = fh.read()
    with open(ck, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(re.sub(r"(?m)^MAX_MAJOR = \d+$", "MAX_MAJOR = 0", text, count=1))
    os.makedirs(os.path.join(repo, "docs", "en"))
    write(repo, "docs/changelog.md", PT)
    write(repo, "docs/en/changelog.md", EN.replace("0" * 16, bump_version.pt_hash(PT)))
    set_all(repo, (0, 0, 0))
    git(repo, "init", "-q")
    git(repo, "-c", "core.autocrlf=false", "add", "-A")
    git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", "commit", "-qm", "0.0.0")
    return repo


def commit(repo, msg):
    git(repo, "-c", "core.autocrlf=false", "add", "-A")
    git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", "commit", "-qm", msg)


def changed(repo):
    return set(git(repo, "diff", "--name-only").split())


def add_entries(repo):
    for path, title, entry in (("docs/changelog.md", "## Antes do 0.1.0", "- **Outra coisa** (12/11): o texto."),
                               ("docs/en/changelog.md", "## Before 0.1.0", "- **Another thing** (12/11): the text.")):
        t = read(repo, path)
        unv = cv.CHANGELOGS["pt" if path == "docs/changelog.md" else "en"][1]
        if f"## {unv}{NL}{NL}" in t:  # into the section that is there (with documentation entries), on top of it
            at = t.index(f"## {unv}{NL}{NL}") + len(f"## {unv}{NL}{NL}")
            write(repo, path, t[:at] + f"{entry}{NL}{NL}" + t[at:])
        else:  # the new section goes on top, above the newest version
            first = re.search(r"^## ", t, re.M).start()
            write(repo, path, t[:first] + f"## {unv}{NL}{NL}{entry}{NL}{NL}" + t[first:])
        check(title in t, f"{path}: o histórico continua")


def add_doc_entries(repo, title=None):
    """Entries of a delivery of documentation only, under "### Documentação" ("### Documentation") of the section
    without a version, made on top when it is not there; with title, under another subsection (not documentation)."""
    for lang, path, entry in (("pt", "docs/changelog.md", "- **Um guia novo** (12/11): o texto."),
                              ("en", "docs/en/changelog.md", "- **A new guide** (12/11): the text.")):
        t = read(repo, path)
        unv = cv.CHANGELOGS[lang][1]
        sub = f"### {title or cv.DOC_TITLE[lang]}{NL}{NL}{entry}{NL}{NL}"
        if f"## {unv}{NL}" in t:
            nxt = re.search(r"^## ", t[t.index(f"## {unv}{NL}") + 3:], re.M)
            at = t.index(f"## {unv}{NL}") + 3 + nxt.start()
            write(repo, path, t[:at] + sub + t[at:])
        else:
            first = re.search(r"^## ", t, re.M).start()
            write(repo, path, t[:first] + f"## {unv}{NL}{NL}" + sub + t[first:])


def main():
    tmp = tempfile.mkdtemp(prefix="devui-bump-")
    try:
        repo = make_repo(tmp)
        code, log = checked(repo)
        check(code == 0, f"0.0.0 com uma entrada sem versão passa (antes do 0.1.0): {log}")

        # refusals at 0.0.0: 1.0.0, back, the same; nothing written
        for args, why in ((["1.0.0"], "abaixo de 1.0.0"), (["0.0.0"], "não está acima"), (["x.y"], "minor, patch")):
            code, log = bump(repo, *args, "--date", "12/11/2026")
            check(code == 1 and why in log and changed(repo) == set(), f"bump {args} recusado sem escrever: {log}")

        # MINOR: 0.1.0, every place written
        code, log = bump(repo, "minor", "--date", "12/11/2026")
        check(code == 0, f"bump minor: {log}")
        files = changed(repo)
        for path, _r, _k in cv.PLACES:
            check(path in files, f"bump minor escreveu {path}")
        check({cv.VERSION_H, "docs/changelog.md", "docs/en/changelog.md"} <= files, f"o cabeçalho e o changelog: {files}")
        check(cv.sdk_version(repo) == (0, 1, 0), "0.0.0 -> 0.1.0")
        pt, en = read(repo, "docs/changelog.md"), read(repo, "docs/en/changelog.md")
        check("## 0.1.0 (12/11/2026), protocolo 1.2" + NL in pt and "## Ainda sem versão" not in pt,
              "o título da versão no pt, com o protocolo do histórico")
        check("## 0.1.0 (12/11/2026), protocol 1.2" + NL in en and "## Not versioned yet" not in en, "e no en")
        check(en.startswith(f"<!-- pt-BR: {bump_version.pt_hash(pt)} -->"), "a marca pt-BR do en acompanha o pt")
        sys_rs = read(repo, cv.SYS_RS)
        fp = cv.headers_fingerprint(repo)
        check(f"// devui-binding-mark: sdk=0.1.0 headers={fp}" + NL in sys_rs
              and f'DEVUI_BINDING_HEADERS_SHA256: &str = "{fp}";' in sys_rs
              and "pub const DEVUI_VERSION_MINOR: u32 = 1;" in sys_rs, "a marca do binding Rust recalculada")
        ota_rs = read(repo, cv.OTA_SYS_RS)
        ofp = cv.headers_fingerprint(repo, cv.OTA_MARK_HEADERS)
        check(f"// devui-binding-mark: sdk=0.1.0 headers={ofp}" + NL in ota_rs
              and f'DEVUI_BINDING_HEADERS_SHA256: &str = "{ofp}";' in ota_rs and ofp != fp,
              "e a do crate do OTA, sobre os cabeçalhos dela")
        code, log = checked(repo)
        check(code == 0, f"check_version passa em 0.1.0: {log}")
        commit(repo, "0.1.0")

        # raising without an entry is refused
        code, log = bump(repo, "patch", "--date", "12/11/2026")
        check(code == 1 and "Ainda sem versão" in log and changed(repo) == set(), f"sem entrada, recusado: {log}")

        # a delivery of documentation only (decision of 11/11): its entries under "### Documentação" are accepted on
        # the published 0.1.0, and alone they do not raise the number
        add_doc_entries(repo)
        code, log = checked(repo)
        check(code == 0, f"entrada de documentação sobre o 0.1.0 passa: {log}")
        before = changed(repo)
        code, log = bump(repo, "patch", "--date", "12/11/2026")
        check(code == 1 and "não sobe a versão" in log and changed(repo) == before and cv.sdk_version(repo) == (0, 1, 0),
              f"só documentação, o bump recusa: {log}")
        commit(repo, "doc")
        # an entry under another subsection is not documentation: it fails, as one with no subsection
        add_doc_entries(repo, "Outra coisa")
        code, log = checked(repo)
        check(code == 1 and "já publicada (0.1.0)" in log, f"entrada não marcada reprova: {log}")
        git(repo, "checkout", "-q", "--", "docs")

        # the control of the changelog: an entry without a version on a published number fails check_version
        add_entries(repo)
        code, log = checked(repo)
        check(code == 1 and "já publicada (0.1.0)" in log, f"entrada sem versão em 0.1.0 reprova: {log}")

        # refusals at 0.1.0: back, the same, 1.0.0
        for args in (["0.0.9"], ["0.1.0"], ["1.0.0"], ["2.0.0"]):
            before = changed(repo)
            code, log = bump(repo, *args)
            check(code == 1 and changed(repo) == before and "recusado" in log, f"bump {args} recusado: {log}")

        # PATCH: 0.1.1, protocol of the newest version
        code, log = bump(repo, "patch", "--date", "13/11/2026")
        check(code == 0 and cv.sdk_version(repo) == (0, 1, 1), f"bump patch: {log}")
        pt = read(repo, "docs/changelog.md")
        check(-1 < pt.find("## 0.1.1 (13/11/2026), protocolo 1.2") < pt.find("## 0.1.0 (12/11/2026)"),
              "a versão nova em cima da anterior")
        v011 = pt[pt.find("## 0.1.1"):pt.find("## 0.1.0")]
        check("- **Outra coisa**" in v011 and "### Documentação" in v011 and "- **Um guia novo**" in v011,
              f"a documentação vai junto na versão nova: {v011}")
        check(checked(repo)[0] == 0, "check_version passa em 0.1.1")
        commit(repo, "0.1.1")

        # MINOR again: PATCH back to 0; an explicit protocol
        add_entries(repo)
        code, log = bump(repo, "minor", "--date", "14/11/2026", "--protocol", "1.3")
        check(code == 0 and cv.sdk_version(repo) == (0, 2, 0), f"bump minor de 0.1.1: {log}")
        check("## 0.2.0 (14/11/2026), protocol 1.3" in read(repo, "docs/en/changelog.md"), "o --protocol")
        commit(repo, "0.2.0")

        # each place left behind fails the check (the control of T33.1)
        for i, (path, pattern, part) in enumerate(cv.PLACES):
            text = read(repo, path)
            write(repo, path, bump_version.sub_once(text, pattern, "0.1.1" if part is None else "7", path))
            code, log = checked(repo)
            check(code == 1 and path in log, f"o lugar {i} ({path}) esquecido reprova: {log}")
            write(repo, path, text)
        check(checked(repo)[0] == 0, "de volta, passa")

        # sys.rs behind the headers: bump refuses, nothing written
        h = os.path.join(repo, "ports/esp-idf/devui/include/devui.h")
        with open(h, "ab") as f:
            f.write(b"/* changed */" + NL.encode())
        commit(repo, "devui.h changed")
        add_entries(repo)
        before = changed(repo)
        code, log = bump(repo, "patch")
        check(code == 1 and "regenere" in log and changed(repo) == before, f"sys.rs atrás, recusado: {log}")
        git(repo, "checkout", "-q", "--", "docs")
        git(repo, "checkout", "-q", "HEAD~1", "--", "ports/esp-idf/devui/include/devui.h")
        commit(repo, "devui.h back")
        check(checked(repo)[0] == 0, "devui.h de volta, passa")

        # the changelog's structure: a title only in pt, a missing current title, the order
        en = read(repo, "docs/en/changelog.md")
        write(repo, "docs/en/changelog.md", en.replace("## 0.2.0 (14/11/2026), protocol 1.3", "## 0.2.0 (15/11/2026), protocol 1.3"))
        code, log = checked(repo)
        check(code == 1 and "diferem" in log, f"títulos diferentes em pt e en reprovam: {log}")
        write(repo, "docs/en/changelog.md", en)
        pt = read(repo, "docs/changelog.md")
        write(repo, "docs/changelog.md", pt.replace("## 0.2.0 (14/11/2026), protocolo 1.3", "## 0.1.9 (14/11/2026), protocolo 1.3"))
        code, log = checked(repo)
        check(code == 1 and "falta o título da versão atual" in log, f"sem o título de 0.2.0 reprova: {log}")
        swapped = pt.replace("## 0.1.1 (13/11/2026)", "## TMP").replace("## 0.1.0 (12/11/2026)", "## 0.1.1 (13/11/2026)") \
            .replace("## TMP", "## 0.1.0 (12/11/2026)")
        write(repo, "docs/changelog.md", swapped)
        code, log = checked(repo)
        check(code == 1 and "da mais nova para a mais velha" in log, f"fora de ordem reprova: {log}")
        write(repo, "docs/changelog.md", pt.replace("## Antes do 0.1.0", "## Antes de tudo"))
        code, log = checked(repo)
        check(code == 1 and "fora da estrutura" in log, f"um título estranho reprova: {log}")
        write(repo, "docs/changelog.md", pt)
        check(checked(repo)[0] == 0, "de volta, passa")

        # MAJOR 1 fails; --release-1.0 gives exactly the 1.0.0 and turns the check's rule
        set_all(repo, (1, 0, 0))
        code, log = checked(repo)
        check(code == 1 and "abaixo de 1.0.0" in log, f"MAJOR 1 reprova: {log}")
        git(repo, "checkout", "-q", "--", ".")
        add_entries(repo)
        code, log = bump(repo, "minor", "--release-1.0")
        check(code == 1 and "só para o 1.0.0" in log, f"--release-1.0 com outro número, recusado: {log}")
        code, log = bump(repo, "1.0.0", "--release-1.0", "--date", "01/12/2026")
        check(code == 0 and cv.sdk_version(repo) == (1, 0, 0) and "MAX_MAJOR = 1" in read(repo, "tools/check_version.py"),
              f"o 1.0.0 do lançamento: {log}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    # and the SDK itself passes
    check(cv.problems() == [], f"o SDK passa: {cv.problems()}")
    print("ok" if failures == 0 else f"{failures} falhas")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
