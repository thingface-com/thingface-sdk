#!/usr/bin/env python3
"""Raises the SDK's version and writes it in every place (P86 of 11/11/2026).

    python tools/bump_version.py minor|patch|X.Y.Z [--date DD/MM/AAAA] [--protocol X.Y]

- MINOR (0.1.0 -> 0.2.0, PATCH back to 0) for what is new to whoever uses the SDK; PATCH (0.1.0 -> 0.1.1) for a fix
  with nothing new to use; in doubt, MINOR (docs/compatibilidade.md, "As versões do SDK"). MAJOR stays 0 until the
  launch: 1.0.0 is refused, except with --release-1.0 on the day of the launch (which also turns MAX_MAJOR of
  tools/check_version.py to 1). Going back, or staying, is refused.
- Whoever delivers to the main what changes the board or the CLI raises the number in the same push. The delivery
  brings its entries under "## Ainda sem versão" (docs/changelog.md) and "## Not versioned yet" (docs/en/changelog.md);
  this script turns those titles into the version's, "## 0.2.0 (12/11/2026), protocolo 1.2" (the date is today's unless
  --date; the protocol is the newest version's, or the history's, unless --protocol), and refuses to raise without them.
  The entries of a delivery of documentation only ("### Documentação" / "### Documentation" inside that section) go
  with the version too, but alone they do not raise it: refused (decision of 11/11).
- Before it, the whole ctest; and, when that was on Windows, `wsl python3 tests/test_devui_build.py`, the tests of
  devui_add_schema that are skipped there (README.md, Tests). And `python tests/test_devui_thing.py Small` on a machine with
  the compiler of the ESP8266 (xtensa-lx106-elf-g++ 10 or newer): without it the ctest skips devui_thing_esp8266.
- Writes devui_version.h and every copy of tools/check_version.py's PLACES (the manifests of the ESP-IDF component and of
  the two Arduino libraries, the CLI, the Rust crates and their locks, the measurement script of the T7.14), and the
  mark of the Rust binding (bindings/rust/devui/src/sys.rs): only devui_version.h changes, so the generator's output
  changes in the mark and in the three DEVUI_VERSION_* constants, written here without the libclang. A sys.rs that is
  behind the headers for another reason stops the script before anything is written, with the regeneration command.
- Updates the pt-BR mark of docs/en/changelog.md when it was up to date with the pt-BR text.
- Ends running tools/check_version.py and then tools/lock_hashes.py with the IDF's python (T45.5 of the OTA): the
  manifest_hash of every examples/*/dependencies.lock.*, which the SDK's own manifest changes at every version. Without
  one that has the build's idf-component-manager (tools/lock_hashes.py, MANAGER), of DEVUI_IDF_PYTHON, the
  IDF_PYTHON_ENV_PATH of export.sh or ~/.espressif/python_env/idf*, the version is written but the script fails, saying
  the locks were not refreshed. Nothing is written when a check before
  the change fails.

No git tag (decision 5 of P86): the version's commit is found by the history of devui_version.h or by the changelog."""

import argparse
import glob
import hashlib
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_version as cv  # noqa: E402

ROOT = cv.ROOT
NL = cv.NL
REGEN = "cargo run --manifest-path bindings/rust/gen/Cargo.toml (com a libclang: bindings/rust/README.md)"


class Refused(Exception):
    pass


def next_version(cur, how, release=False):
    if how == "minor":
        new = (cur[0], cur[1] + 1, 0)
    elif how == "patch":
        new = (cur[0], cur[1], cur[2] + 1)
    else:
        m = re.fullmatch(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)", how)
        if not m:
            raise Refused(f"{how}: minor, patch ou X.Y.Z")
        new = tuple(int(x) for x in m.groups())
    if new <= cur:
        raise Refused(f"{cv.text_of(new)} não está acima de {cv.text_of(cur)}: o número não volta nem repete")
    if release:
        if new != (1, 0, 0):
            raise Refused(f"--release-1.0 é só para o 1.0.0, não {cv.text_of(new)}")
    elif new[0] > cv.MAX_MAJOR:
        raise Refused(f"{cv.text_of(new)}: o SDK fica abaixo de 1.0.0 até o lançamento (o 1.0.0 é decisão do dia do "
                      f"lançamento: --release-1.0)")
    return new


def sub_once(text, pattern, value, path):
    found = list(re.finditer(pattern, text, re.M))
    if len(found) != 1:
        raise Refused(f"{path}: {pattern} aparece {len(found)} vezes (esperada 1)")
    m = found[0]
    return text[:m.start(1)] + value + text[m.end(1):]


def pt_hash(text):
    """The pt-BR mark of an en page (tools/devui_docs.py pt_hash): the first 16 hex of the SHA-256 of its LF text."""
    return hashlib.sha256(text.replace("\r\n", NL).encode("utf-8")).hexdigest()[:16]


def protocol_of(root, override):
    if override:
        if not re.fullmatch(r"\d+\.\d+", override):
            raise Refused(f"--protocol {override}: X.Y")
        return override
    secs = cv.changelog(root, "pt")
    for kind, data, _t, _ln, _b in secs:
        if kind == "version":
            return data[2]
    for _lvl, t, _i in cv.headings(cv.read(root, cv.CHANGELOGS["pt"][0])):
        m = re.search(r"\bprotocolo (\d+\.\d+)\b", t, re.I)
        if m:
            return m.group(1)
    raise Refused("o protocolo da versão não se acha no changelog: passe --protocol X.Y")


def bump(root, how, date=None, protocol=None, release=False):
    """Writes the new version in every place; returns it. Refused (nothing written) when a check fails first."""
    before = cv.problems(root, before_bump=True)
    if before:
        raise Refused("conserte antes de subir:" + NL + NL.join(f"  {b}" for b in before))
    cur = cv.sdk_version(root)
    new = next_version(cur, how, release)
    date = date or time.strftime("%d/%m/%Y")
    if not re.fullmatch(r"\d\d/\d\d/\d{4}", date):
        raise Refused(f"--date {date}: DD/MM/AAAA")
    proto = protocol_of(root, protocol)

    # the mark of the binding must be the headers' of now: otherwise sys.rs is behind for a reason this script does not
    # write (devui.h changed), and only the generator gives it
    for sys_path, headers in cv.BINDINGS:
        marks = cv.MARK.findall(cv.read(root, sys_path))
        if len(marks) != 1 or marks[0][1] != cv.headers_fingerprint(root, headers):
            raise Refused(f"{sys_path}: a marca não é a dos cabeçalhos de agora; regenere antes: {REGEN}")

    # the changelogs: the entries without a version become the version's, in both languages
    out = {}
    for lang, (path, unversioned, word, _before) in cv.CHANGELOGS.items():
        text = cv.read(root, path)
        secs = [s for s in cv.changelog(root, lang) if s[0] == "unversioned"]
        if not secs or not cv.has_entries(secs[0][4]):
            raise Refused(f"{path}: a versão nova precisa das entradas dela em \"## {unversioned}\" (o que muda para "
                          f"quem usa o SDK)")
        if not cv.split_entries(secs[0][4], lang)[0]:
            raise Refused(f"{path}: em \"## {unversioned}\" só há entradas de documentação "
                          f"(\"### {cv.DOC_TITLE[lang]}\"): a entrega só de documentação não sobe a versão; elas vão "
                          f"junto na próxima")
        title = f"## {cv.text_of(new)} ({date}), {word} {proto}"
        out[path] = sub_once(text, rf"^(## {re.escape(unversioned)})[ \t]*\r?$", title, path)

    en_path, pt_path = cv.CHANGELOGS["en"][0], cv.CHANGELOGS["pt"][0]
    mark = re.match(r"\A<!-- pt-BR: ([0-9a-f]{16}) -->", out[en_path])
    if mark and mark.group(1) == pt_hash(cv.read(root, pt_path)):
        out[en_path] = out[en_path][:mark.start(1)] + pt_hash(out[pt_path]) + out[en_path][mark.end(1):]

    # the header and the copies
    h = cv.read(root, cv.VERSION_H)
    for p, n in zip(cv.PARTS, new):
        h = sub_once(h, rf"^#define DEVUI_VERSION_{p} (\d+)$", str(n), cv.VERSION_H)
    out[cv.VERSION_H] = h
    for path, pattern, part in cv.PLACES:
        text = out.get(path) or cv.read(root, path)
        out[path] = sub_once(text, pattern, cv.text_of(new) if part is None else str(new[part]), path)

    if release:
        tool = "tools/check_version.py"
        out[tool] = sub_once(cv.read(root, tool), r"^MAX_MAJOR = (\d+)$", "1", tool)

    if release:
        cv.MAX_MAJOR = 1  # this process checks at the end with the rule just written
    for path, text in out.items():
        with open(os.path.join(root, path), "w", encoding="utf-8", newline="") as f:
            f.write(text)

    # the fingerprint of the headers as they are now (devui_version.h changed)
    for sys_path, headers in cv.BINDINGS:
        fp = cv.headers_fingerprint(root, headers)
        s = cv.read(root, sys_path)
        s = sub_once(s, r"^// devui-binding-mark: sdk=\S+ headers=([0-9a-f]{64})$", fp, sys_path)
        s = sub_once(s, r'^pub const DEVUI_BINDING_HEADERS_SHA256: &str = "([0-9a-f]{64})";$', fp, sys_path)
        with open(os.path.join(root, sys_path), "w", encoding="utf-8", newline="") as f:
            f.write(s)
    return new


def manager_of(py):
    """The version of the idf-component-manager of that python; None without one."""
    try:
        r = subprocess.run([py, "-c", "from importlib.metadata import version; print(version('idf-component-manager'))"],
                           capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return r.stdout.strip() if r.returncode == 0 else None


def idf_python():
    """(python, why not): the first with the idf-component-manager of the build (MANAGER; another version writes other
    hashes) among DEVUI_IDF_PYTHON, the env of export.sh (IDF_PYTHON_ENV_PATH) and ~/.espressif/python_env/idf*, the
    newest first. Without one, None and the reason, with what each of them has."""
    from lock_hashes import MANAGER  # here: a root with no locks may not have that file
    cands = [os.environ["DEVUI_IDF_PYTHON"]] if os.environ.get("DEVUI_IDF_PYTHON") else []
    envs = [os.environ["IDF_PYTHON_ENV_PATH"]] if os.environ.get("IDF_PYTHON_ENV_PATH") else []
    envs += sorted(glob.glob(os.path.join(os.path.expanduser("~"), ".espressif", "python_env", "idf*")), reverse=True)
    for e in envs:
        cands += [os.path.join(e, "Scripts", "python.exe"), os.path.join(e, "bin", "python")]
    seen = []
    for c in dict.fromkeys(cands):
        if os.path.isfile(c):
            have = manager_of(c)
            if have == MANAGER:
                return c, ""
            seen.append(f"{c}: {have or 'nenhum'}")
    return None, (f"sem um python com o idf-component-manager {MANAGER}, o do build do IDF 5.5.5 ("
                  + ("; ".join(seen) or "nenhum em DEVUI_IDF_PYTHON nem em ~/.espressif/python_env/idf*")
                  + f"). Num venv à parte: pip install idf-component-manager=={MANAGER}, e DEVUI_IDF_PYTHON=<o python dele>")


def refresh_locks(root):
    """tools/lock_hashes.py of the root with the IDF's python: (ok, what it said). A root without the examples' locks
    (the tests' temporary repository) has nothing to refresh."""
    ex = os.path.join(root, "examples")
    if not glob.glob(os.path.join(ex, "*", "dependencies.lock.*")):
        return True, "sem dependencies.lock nos exemplos"
    py, why = idf_python()
    if py is None:
        return False, f"os dependencies.lock dos exemplos NÃO foram refeitos: {why}; depois, <esse python> tools/lock_hashes.py"
    r = subprocess.run([py, os.path.join(root, "tools", "lock_hashes.py"), "--root", root], capture_output=True,
                       text=True, encoding="utf-8", errors="replace")
    return r.returncode == 0, (r.stdout + r.stderr).strip()


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("how", help="minor, patch ou X.Y.Z")
    ap.add_argument("--date", help="a data do título no changelog, DD/MM/AAAA (padrão: hoje)")
    ap.add_argument("--protocol", help="a versão do protocolo devui.1 no título (padrão: a da versão anterior)")
    ap.add_argument("--release-1.0", dest="release", action="store_true", help="só no dia do lançamento: o 1.0.0")
    ap.add_argument("--root", default=ROOT, help=argparse.SUPPRESS)
    a = ap.parse_args(argv)
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    root = os.path.abspath(a.root)
    try:
        cur = cv.sdk_version(root)
        new = bump(root, a.how, a.date, a.protocol, a.release)
    except (Refused, OSError, ValueError) as e:
        print(f"bump_version: recusado, nada escrito: {e}")
        return 1
    print(f"bump_version: {cv.text_of(cur)} -> {cv.text_of(new)}")
    bad = cv.problems(root)
    if bad:
        print("bump_version: o check_version reprovou depois de escrever:")
        print(NL.join(f"  {b}" for b in bad))
        return 1
    print(f"bump_version: {len(cv.PLACES)} lugares de {len({p for p, _r, _k in cv.PLACES})} arquivos, a marca do binding "
          f"Rust e o changelog pt e en; check_version passa")
    print(f"bump_version: com a libclang, confira o binding: {REGEN.split(' (')[0]} -- --check")
    ok, said = refresh_locks(root)
    print(f"bump_version: {said}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
