#!/usr/bin/env python3
"""License check of the SDK (F2 T16.1): the SDK is Apache-2.0 (D25), and no file under a copyleft licence of the GNU
family (General Public, Lesser, Affero) may live in it. The adapter of a front under such a licence lives outside the
SDK (scope §6.15, D24).

    python tools/check_licenses.py [ROOT]

ROOT defaults to the repository. What is read: every file under ROOT, text and binary, except the folders of builds
and of fetched dependencies (SKIP_DIRS, SKIP_GLOBS: build-gcc, build-clang); and, in a git repository, every file git
would keep (tracked, or new and not ignored) even inside a folder of that list, so a component called build or a new
target/ that no .gitignore covers does not hide what it holds. A text in UTF-16 (by its BOM) is read as such, so
are the UTF-16 strings of a binary, and the files inside an archive or a compressed file (zip, tar, gzip, bzip2, xz),
down to three levels. A symbolic link to a place outside ROOT fails: the repository keeps only the link, and what the
build takes through it is not checked.

A file fails when it carries:
  - an SPDX-License-Identifier naming one of those licences, alone or in an expression;
  - the licence's name or its usual header ("... Public License as published by ..."), even wrapped across comment
    lines; in a text file, also the short identifiers (the three letters, with or without a version; in lower case
    only with a version, as in a manifest's "license" field);
  - a fingerprint of a known work under such a licence that ships no header at all (FINGERPRINTS): the Lite edition
    of ESP-DASH carries its licence only in LICENSE and README, and its front is a gzip array, so its sources would pass
    the two rules above.

A file is let through only by an entry of EXCEPTIONS (path relative to ROOT, with the reason), empty by default; an
entry that matches nothing fails too, so a stale exception does not stay behind. Exit 0 when clean; 1 on a finding,
on a stale exception, on an archive that does not open, on a git that cannot list a repository, or when nothing was
read (a check that read nothing proves nothing); 2 on a bad usage.

The third-party code the SDK ships under its own permissive licence (THIRD_PARTY: Monocypher, in devui_ota, P87; the
QR Code generator, in devui_qr; the IBM Plex fonts, in visual/thingface-ui) must
keep its licence file beside it and be named, with its licence, in the NOTICE at ROOT, wherever its folder is (in the
repository, ports/esp-idf/devui_ota/monocypher; in the package of the component, monocypher/): a copy without them
fails.

Limits: a payload encoded inside a source (the gzip array of a C file, base64) is not opened; a licence named only in
another language is not seen. The regular expressions are written so that this file and its test do not match
themselves."""

import bz2
import fnmatch
import gzip
import io
import lzma
import os
import re
import subprocess
import sys
import tarfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Builds (CMake, idf.py build/<target>, cargo, the ESP-IDF that esp-idf-sys fetches into .embuild), fetched
# dependencies and caches: not part of the SDK's source, unless git keeps a file in one of them.
# (.pio: PlatformIO's builds and libraries, and .dummy: what the pioarduino writes when it rebuilds the core with a
# custom_sdkconfig; both in tools/placa-com-tela, ignored by git)
SKIP_DIRS = {".git", "build", "managed_components", "target", ".embuild", "node_modules", "__pycache__", ".ccache",
             ".pio", ".dummy", ".vscode", ".idea"}
# and the build folders named after their compiler or target (build-gcc, build-clang, build_esp32s3): the suite builds
# gcc and clang in the same copy, and in the VM's copy, which has no .git, the second run would read the first one's
# logs (build-gcc/Testing/Temporary/LastTest.log, decision 25 of 18/10)
SKIP_GLOBS = ("build-*", "build_*")


def skipped(name):
    """Whether a folder of this name is left out of the walk (a build's or a fetched dependency's)."""
    return name in SKIP_DIRS or any(fnmatch.fnmatchcase(name, g) for g in SKIP_GLOBS)

# path relative to ROOT, with forward slashes -> why it may stay. Empty: nothing is let through.
_MPL = "the text of the MPL-2.0 itself, whose section 1.12 names the licenses a recipient may choose; the files are MPL-2.0 only"
EXCEPTIONS = {
    "third_party/rtc/libdatachannel/LICENSE": _MPL,
    "third_party/rtc/libjuice/LICENSE": _MPL,
}

# Third-party code under its own permissive licence: (a file that marks its folder, the licence file that must sit
# beside it, the words the NOTICE at ROOT must hold for it). The folder's path relative to ROOT must be in the NOTICE
# too, so a moved copy is named where it is.
THIRD_PARTY = [("monocypher-ed25519.c", "LICENCE.md", ("Monocypher 4.0.2", "2-clause BSD", "CC0-1.0")),
               ("qrcodegen.c", "LICENSE", ("QR Code generator library 1.8.0", "MIT License")),
               ("ibm-plex-sans-latin-400.woff2", "LICENSE", ("IBM Plex", "SIL Open Font License 1.1"))]

MAX_DEPTH = 3  # archives inside archives
MAX_UNPACKED = 256 * 1024 * 1024  # bytes of one file taken out of an archive
SHOWN = 5  # findings printed per file; the rest is counted

_SEP = r"[\s*#/;!%'\"<>|-]+"  # between the words of a wrapped comment: blanks, comment leaders and quotes
_FAMILY = r"(?:A|L)?G[P]L"  # the bracket keeps this source from matching its own rule
_SUFFIX = r"(?:\+|-only|-or-later)?\b"

# (name, a piece of every match in lower case, pattern): the piece is looked for first, so a large file without it
# costs one search instead of one regular expression each
PATTERNS = [
    ("SPDX", "spdx-license-identifier",
     re.compile(r"SPDX-License-Identifier:[^\n]*?\b" + _FAMILY + r"-", re.IGNORECASE)),
    ("nome da licença", "public",
     re.compile(r"\b(?:Affero" + _SEP + r"|Lesser" + _SEP + r"|Library" + _SEP + r")?General" + _SEP + r"Public"
                + _SEP + r"Licen[cs]e\b", re.IGNORECASE)),
]
# only in text: in a binary, three letters between word boundaries turn up by chance
TEXT_PATTERNS = [
    ("identificador", "g" + "pl",
     re.compile(r"\b(?:" + _FAMILY + r"(?:v?\d[\d.]*)?|(?i:[al]?g[p]l)-?v?\d[\d.]*)" + _SUFFIX)),
]
# known works under the GNU copyleft that carry no header; each entry names the work it points to
ESPDASH = "ESP-DASH (Lite)"
FINGERPRINTS = [
    (ESPDASH, "espd" + "ash", re.compile(r"(?<![A-Za-z_])ESPD[a]sh(?![A-Za-z_])")),
    (ESPDASH, "dash_" + "html", re.compile(r"(?<![A-Za-z_])DASH[_]HTML(?![A-Za-z_])")),
    (ESPDASH, "espd" + "ash", re.compile(r"espdash[.]pro", re.IGNORECASE)),
    (ESPDASH, "esp-" + "dash", re.compile(r"ESP-DASH[ \t]+Lite", re.IGNORECASE)),
]
RULES = ([(n, k, rx, False) for n, k, rx in PATTERNS] + [(n, k, rx, True) for n, k, rx in TEXT_PATTERNS]
         + [("obra conhecida: " + w, k, rx, False) for w, k, rx in FINGERPRINTS])


def _views(data):
    """The texts a file is read as, each with whether it is a binary's (the short identifiers are left out there)."""
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):  # a text in UTF-16, by its BOM
        return [(data.decode("utf-16", "replace"), False)]
    binary = b"\0" in data[:8192]
    views = [(data.decode("latin-1"), binary)]
    if binary:  # the UTF-16 strings of a binary (Windows resources), at an even and at an odd offset
        views += [(data[i:].decode("utf-16-le", "replace"), True) for i in (0, 1)]
    return views


_STREAMS = [(b"\x1f\x8b", lambda f: gzip.GzipFile(fileobj=f)), (b"BZh", bz2.BZ2File), (b"\xfd7zXZ\0", lzma.LZMAFile)]


def _unpacked(data):
    """The files inside an archive or a compressed file, as [(name, bytes)]; [] for anything else."""
    for magic, opener in _STREAMS:
        if data.startswith(magic):
            with opener(io.BytesIO(data)) as f:
                return [("", f.read(MAX_UNPACKED + 1))]
    if data[:4] == b"PK\x03\x04":
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            return [(i.filename, z.open(i).read(MAX_UNPACKED + 1)) for i in z.infolist() if not i.is_dir()]
    if data[257:262] == b"ustar":
        with tarfile.open(fileobj=io.BytesIO(data)) as t:
            return [(m.name, t.extractfile(m).read(MAX_UNPACKED + 1)) for m in t.getmembers() if m.isfile()]
    return []


def scan_bytes(data, depth=0):
    """The findings of one file's contents: a sorted list of (member, line, rule, matched text); member is "" for the
    file itself and "!name" for a file inside it (line 0: the finding is about the whole member)."""
    found = set()
    for text, binary in _views(data):
        low = text.lower()
        for name, piece, rx, text_only in RULES:
            if (text_only and binary) or piece not in low:
                continue
            for m in rx.finditer(text):
                line = text.count("\n", 0, m.start()) + 1
                found.add(("", line, name, " ".join(m.group(0).split())[:80]))
    if depth >= MAX_DEPTH:
        return sorted(found)
    try:
        members = _unpacked(data)
    except Exception as e:  # noqa: BLE001 - any archive that does not open is reported, whatever the library raises
        found.add(("", 0, "arquivo compactado que não abre", f"{type(e).__name__}: {e}"[:80]))
        members = []
    for name, payload in members:
        where = "!" + (name or "(descompactado)")
        if len(payload) > MAX_UNPACKED:
            found.add((where, 0, "grande demais para ler", f"mais de {MAX_UNPACKED} bytes"))
            continue
        for member, line, rule, what in scan_bytes(payload, depth + 1):
            found.add((where + member, line, rule, what))
    return sorted(found)


def scan_file(path):
    with open(path, "rb") as f:
        return scan_bytes(f.read())


def _git_files(root):
    """What git would keep under root (tracked, or new and not ignored), as paths relative to it; None when git does
    not list it (not a repository, or no git)."""
    try:
        r = subprocess.run(["git", "-C", root, "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                           capture_output=True, timeout=300)
    except (OSError, subprocess.SubprocessError):
        return None
    if r.returncode != 0:
        return None
    return [p for p in r.stdout.decode("utf-8", "surrogateescape").split("\0") if p]


def walk(root):
    """The files to read, as a sorted list of (full path, path relative to root with forward slashes), and the
    problems of finding them."""
    out = {}
    problems = []

    def add(full):
        out.setdefault(os.path.relpath(full, root).replace(os.sep, "/"), full)

    def tree(top):
        for here, dirs, files in os.walk(top):
            # a link to a folder is not followed by os.walk: it is checked as an entry of its own
            add_links = [d for d in dirs if os.path.islink(os.path.join(here, d))]
            dirs[:] = [d for d in dirs if not skipped(d) and d not in add_links]
            for name in files + add_links:
                if name != ".git":  # in a git worktree, .git is a file pointing to the repository
                    add(os.path.join(here, name))

    tree(root)
    listed = _git_files(root)
    if listed is None:
        if os.path.exists(os.path.join(root, ".git")):
            problems.append(f"{root}: git não listou o repositório; sem ele, uma pasta como build/ esconde o que tem")
    else:
        for rel in listed:
            full = os.path.join(root, *rel.rstrip("/").split("/"))
            if os.path.isdir(full) and not os.path.islink(full):
                tree(full)  # a submodule or a repository inside
            elif os.path.lexists(full):
                add(full)
    return sorted((full, rel) for rel, full in out.items()), problems


def _inside(path, root):
    try:
        return os.path.commonpath([os.path.normcase(path), os.path.normcase(root)]) == os.path.normcase(root)
    except ValueError:  # another drive
        return False


def check(root, exceptions=None):
    """Returns (files read, problems): each problem is a line ready to print."""
    exceptions = EXCEPTIONS if exceptions is None else exceptions
    files, problems = walk(root)
    real_root = os.path.realpath(root)
    used = set()
    count = 0
    for full, rel in files:
        if os.path.islink(full):
            target = os.path.realpath(full)
            if not _inside(target, real_root):
                problems.append(f"{rel}: link simbólico para fora do SDK ({ascii(target)}): o que ele traz não é "
                                "verificado; ponha o conteúdo dentro do SDK (e ele passa por esta checagem) ou tire o "
                                "link")
                continue
            if not os.path.isfile(target):
                continue  # a folder inside root is read where it is; a broken link brings nothing
        elif not os.path.isfile(full):
            continue
        count += 1
        try:
            found = scan_file(full)
        except OSError as e:
            problems.append(f"{rel}: não foi lido ({e.strerror or e})")
            continue
        if not found:
            continue
        if rel in exceptions:
            used.add(rel)
            continue
        for member, line, name, what in found[:SHOWN]:
            problems.append(f"{rel}{member}:{line}: {name}: {ascii(what)}")
        if len(found) > SHOWN:
            problems.append(f"{rel}: ... e mais {len(found) - SHOWN} achado(s) no mesmo arquivo")
    for rel in sorted(set(exceptions) - used):
        if not os.path.isdir(os.path.join(root, os.path.dirname(os.path.dirname(rel)))):
            continue  # a package of one component: that part of the SDK is not in it
        problems.append(f"{rel}: exceção sem achado (o arquivo sumiu ou ficou limpo); tire-a de EXCEPTIONS")
    problems.extend(third_party_problems(root, files))
    if count == 0:
        problems.append(f"{root}: nenhum arquivo lido")
    return count, problems


def third_party_problems(root, files):
    """The THIRD_PARTY code found among files: its licence file beside it, and the NOTICE at root naming it, its
    licence and its folder."""
    out = []
    notice_path = os.path.join(root, "NOTICE")
    notice = None
    for marker, licence, words in THIRD_PARTY:
        for full, rel in files:
            if os.path.basename(rel) != marker:
                continue
            folder = os.path.dirname(rel)
            if not os.path.isfile(os.path.join(os.path.dirname(full), licence)):
                out.append(f"{rel}: código de terceiros sem o arquivo de licença {licence} ao lado")
            if notice is None:
                try:
                    with open(notice_path, encoding="utf-8") as f:
                        notice = " ".join(f.read().split())  # the NOTICE's lines wrap anywhere
                except OSError:
                    notice = ""
            need = list(words) + [folder + "/" if folder else licence]
            missing = [w for w in need if w not in notice]
            if missing:
                out.append(f"NOTICE: não nomeia o código de terceiros de {folder or '.'}/ (falta: "
                           f"{', '.join(missing)})")
    return out


HOW_TO = """Como resolver: um arquivo sob essa licença sai do SDK (o adaptador de um front assim vive fora do SDK, no
projeto de quem o usa). Se o achado é só uma menção (um documento que fala da licença, um vetor de teste), ponha o
caminho em EXCEPTIONS de tools/check_licenses.py com o motivo; uma pasta de build ou de dependências baixadas fica de
fora pelo SKIP_DIRS (e SKIP_GLOBS), desde que o git a ignore."""


def main(argv):
    try:
        sys.stdout.reconfigure(errors="backslashreplace")  # a path in a script the console cannot show
    except (AttributeError, ValueError):
        pass
    if len(argv) > 1 or (argv and argv[0].startswith("-")):
        print(__doc__)
        return 2
    root = os.path.abspath(argv[0]) if argv else ROOT
    if not os.path.isdir(root):
        print(f"{root}: não é uma pasta")
        return 2
    count, problems = check(root)
    for p in problems:
        print(p)
    if problems:
        print(f"licenças: reprovado ({count} arquivos lidos)")
        print(HOW_TO)
        return 1
    print(f"licenças: limpo ({count} arquivos lidos, {len(EXCEPTIONS)} exceções)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
