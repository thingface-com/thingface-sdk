#!/usr/bin/env python3
"""Tests of tools/devui_trust.py, the trust profiles of the ESP-IDF port (F1 T2.10, T2.11): every root and order key is
generated here, by openssl, never the real ones.

    python tests/test_trust.py [<C compiler>]

release: the right files with their pins pass, and the image built from the header passes check-bin; a test root (one
made a minute ago and one that says TEST), a staging root of the SDK, an order key of test, a missing order key, a root
missing, a P-384 key, two equal keys or roots, another certificate of a root's key (by the certificate's pin), a
root's key pinned otherwise (by the key's pin), an order key that is a root's key or off the curve, odd lines in the
pins, the SDK's own (empty) pins, and a release without the owner key, without its pin or with another (answer 24
of 26/10) are refused. dev: the SDK's staging roots, with the test roots beside them; a production root among them
is refused, also as another certificate of its key, and in bytes that hash differently but that mbedTLS reads the
same (a byte after it, a longer DER length), refused as unreadable, as a test root in those
bytes is. check-bin: an image with a key changed, with a count above 3, with no block or with
two, and with the roots of another profile is refused. With a C compiler, the generated header is compiled (only
with the sdkconfig option of its profile) and its bytes are the image; without one, that case says so and fails."""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TOOL = os.path.join(ROOT, "tools", "devui_trust.py")
TRUST = os.path.join(ROOT, "ports", "esp-idf", "devui", "trust")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui_trust  # noqa: E402

failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


def openssl(*args):
    env = dict(os.environ, MSYS_NO_PATHCONV="1", MSYS2_ARG_CONV_EXCL="*")  # Git Bash: "-subj /O=..." is not a path
    subprocess.run(["openssl", *args], check=True, capture_output=True, env=env)


def root(d, name, subject, curve="prime256v1", key=None):
    """A self-signed root; key: an existing key (another certificate of the same key), else a new one."""
    crt = os.path.join(d, name + ".crt")
    if key is None:
        key = os.path.join(d, name + ".key")
        new = ["-newkey", "ec", "-pkeyopt", f"ec_paramgen_curve:{curve}", "-keyout", key]
    else:
        new = ["-key", key]
    openssl("req", "-x509", *new, "-nodes", "-days", "30", "-subj", subject,
            "-addext", "basicConstraints=critical,CA:TRUE", "-out", crt)
    return key, crt


def order_key(d, name, curve="prime256v1"):
    key, pub = os.path.join(d, name + ".key"), os.path.join(d, name + ".pub.pem")
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", f"ec_paramgen_curve:{curve}", "-out", key)
    openssl("pkey", "-in", key, "-pubout", "-out", pub)
    return pub


def read(p):
    with open(p, encoding="utf-8") as f:
        return f.read()


def write(p, text):
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def cert_sha(path):
    return devui_trust.load_certs(path, "t")[0].sha256


def point_sha(path):
    return hashlib.sha256(devui_trust.load_key(path, "t")).hexdigest()


def root_key_sha(path):
    return hashlib.sha256(devui_trust.load_certs(path, "t")[0].point).hexdigest()


def root_pins(active, backup):
    """The two pins of each root: its certificate's hash and its key's."""
    return (f"root-active {cert_sha(active)}\nroot-active-key {root_key_sha(active)}\n"
            f"root-backup {cert_sha(backup)}\nroot-backup-key {root_key_sha(backup)}\n")


def run(*args):
    r = subprocess.run([sys.executable, TOOL, *args], capture_output=True, text=True, encoding="utf-8")
    return r.returncode, r.stdout + r.stderr


OWNER = []  # the "production" owner key of this test, made in main (F3 T4.6)


def release_dir(base, name, roots, keys, owner=OWNER):
    """A folder as the ceremony writes it: roots.pem and order-<role>.pub.pem (None: that file missing), and the owner
    key of the api, owner.pub.pem (answer 24 of 26/10; owner [] or None: missing)."""
    d = os.path.join(base, name)
    os.makedirs(d)
    write(os.path.join(d, "roots.pem"), "".join(read(r) for r in roots))
    for role, k in zip(devui_trust.ROLES_KEYS, keys):
        if k is not None:
            shutil.copy(k, os.path.join(d, devui_trust.KEY_FILES[role]))
    if owner:
        shutil.copy(owner[0] if isinstance(owner, list) else owner, os.path.join(d, "owner.pub.pem"))
    return d


def configure_release(d, pins, out):
    return run("configure", "--profile", "release", "--release-dir", d, "--pins", pins,
               "--nonprod", os.path.join(TRUST, "nonproduction.sha256"), "--out", out)


def compile_header(cc, out, tmp, name, define):
    """Compiles the generated header with one sdkconfig option (None: none) defined; the compiler's return code."""
    src = os.path.join(tmp, name + ".c")
    write(src, '#include "devui_trust_gen.h"\nint devui_x(void) { return (int)devui_order_keys.count; }\n')
    flags = [f"-D{define}=1"] if define else []
    return subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-c", *flags, "-I", out, src, "-o",
                           os.path.join(tmp, name + ".o")], capture_output=True).returncode


def image(cc, out, tmp, name, define):
    """The bytes of the generated header's two blocks, as a firmware image would hold them, between filler."""
    src, exe = os.path.join(tmp, name + ".c"), os.path.join(tmp, name + ".exe")
    write(src, '#include <stdio.h>\n#include "devui_trust_gen.h"\n'
               "int main(int argc, char **argv) {\n"
               '    FILE *f = fopen(argv[1], "wb");\n'
               '    fputs("filler devui.1 before", f);\n'
               "    fwrite(&devui_trust_roots, sizeof devui_trust_roots, 1, f);\n"
               '    fputs("between", f);\n'
               "    fwrite(&devui_order_keys, sizeof devui_order_keys, 1, f);\n"
               '    fputs("and", f);\n'
               "    fwrite(&devui_owner_keys, sizeof devui_owner_keys, 1, f);\n"
               '    fputs("after", f);\n'
               "    return fclose(f) != 0;\n}\n")
    subprocess.run([cc, "-std=c99", "-Wall", "-Werror", f"-D{define}=1", "-I", out, src, "-o", exe], check=True)
    img = os.path.join(tmp, name + ".bin")
    subprocess.run([exe, img], check=True)
    return img


def flip_root(data):
    """The image with one base64 character of the first root changed (still valid base64: another certificate)."""
    i = data.index(b"-----BEGIN CERTIFICATE-----", data.index(devui_trust.MAGIC_ROOTS)) + 28 + 40
    return data[:i] + (b"B" if data[i:i + 1] != b"B" else b"C") + data[i + 1:]


def main(argv):
    cc = argv[0] if argv else None
    tmp = tempfile.mkdtemp(prefix="devui-trust-")
    try:
        g = os.path.join(tmp, "gen")
        os.makedirs(g)
        # the "production" of this test: two roots and three order keys made now, and pins with their hashes
        _, ra = root(g, "prod-a", "/O=ThingFace/CN=ThingFace Root A")
        _, rb = root(g, "prod-b", "/O=ThingFace/CN=ThingFace Root B")
        keys = [order_key(g, r) for r in devui_trust.ROLES_KEYS]
        OWNER.append(order_key(g, "owner"))  # the api's owner key (F3 T4.6), pinned as owner
        owner_pin = f"owner {point_sha(OWNER[0])}\n"
        pins = os.path.join(tmp, "production.sha256")
        write(pins, "# test pins\n" + root_pins(ra, rb)
              + "".join(f"{r} {point_sha(k)}\n" for r, k in zip(devui_trust.ROLES_KEYS, keys)) + owner_pin)
        _, rt = root(g, "test-now", "/O=ThingFace/CN=made a minute ago")  # no mark at all
        # another certificate of the active root's key, with the same subject: mbedTLS would take it as that root
        _, ra2 = root(g, "prod-a-again", "/O=ThingFace/CN=ThingFace Root A", key=os.path.join(g, "prod-a.key"))
        _, rtm = root(g, "test-mark", "/O=ThingFace TEST - not for production/CN=ThingFace TEST Root A")
        _, r384 = root(g, "p384", "/O=ThingFace/CN=P-384", "secp384r1")
        kt = order_key(g, "order-test")
        k384 = order_key(g, "order-384", "secp384r1")
        staging = os.path.join(TRUST, "staging", "roots.pem")
        staging_keys = [os.path.join(TRUST, "staging", devui_trust.KEY_FILES[r]) for r in devui_trust.ROLES_KEYS]

        # ---- release
        out = os.path.join(tmp, "out-ok")
        d = release_dir(tmp, "ok", [ra, rb], keys)
        rc, txt = configure_release(d, pins, out)
        check(rc == 0, f"release: as raízes e chaves certas com os pins passam ({txt.strip()[:120]})")
        exp = json.loads(read(os.path.join(out, "devui_trust_expect.json"))) if rc == 0 else {}
        check(exp.get("roots") == [cert_sha(ra), cert_sha(rb)], "release: a ativa primeiro, depois a de reserva")
        check(exp.get("order_keys") == [point_sha(k) for k in keys], "release: as três chaves de ordens, na ordem")
        check(exp.get("owner_keys") == [point_sha(OWNER[0])], "release: a chave de posse fixada")
        # answer 24 of 26/10 (F3 T4.6): the release never goes without the owner key; only dev (and endpoint) may
        rc, txt = configure_release(release_dir(tmp, "sem-posse", [ra, rb], keys, owner=None), pins,
                                    os.path.join(tmp, "o-sem-posse"))
        check(rc == 1 and "sem a chave de posse" in txt and "owner.pub.pem" in txt
              and not os.path.exists(os.path.join(tmp, "o-sem-posse", "devui_trust_gen.h")),
              f"release: sem owner.pub.pem, recusa com a mensagem e nenhum cabeçalho ({txt.strip()[:100]})")
        pno = os.path.join(tmp, "pins-sem-owner")
        write(pno, read(pins).replace(owner_pin, ""))
        rc, txt = configure_release(d, pno, os.path.join(tmp, "o-pno"))
        check(rc == 1 and "falta owner" in txt, "release: pins sem a chave de posse (owner), recusa")
        kow = order_key(g, "owner-test")
        rc, txt = configure_release(release_dir(tmp, "posse-teste", [ra, rb], keys, owner=kow), pins,
                                    os.path.join(tmp, "o-posse-teste"))
        check(rc == 1 and "não é a chave de posse de produção" in txt, "release: uma chave de posse não fixada, recusa")
        rc, txt = configure_release(release_dir(tmp, "posse-stg", [ra, rb], keys,
                                                owner=os.path.join(TRUST, "staging", "owner.pub.pem")), pins,
                                    os.path.join(tmp, "o-posse-stg"))
        check(rc == 1 and "não é a chave de posse de produção" in txt,
              "release: a chave de posse de staging do SDK, recusa")

        rc, txt = configure_release(os.path.join(tmp, "nada"), pins, os.path.join(tmp, "o1"))
        check(rc == 1 and "TM.8" in txt and "roots.pem" in txt, "release: sem os arquivos de produção, recusa (TM.8)")
        rc, txt = configure_release(d, os.path.join(TRUST, "production.sha256"), os.path.join(tmp, "o2"))
        check(rc == 1 and "root-active" in txt, "release: com os pins do SDK, as raízes de teste recusadas")
        rc, txt = configure_release(os.path.join(TRUST, "release"), os.path.join(TRUST, "production.sha256"),
                                    os.path.join(tmp, "o2b"))
        check(rc == 0 and "ThingFace Root A" in txt,
              f"release: os arquivos de produção do SDK (TM.8) com os pins do SDK passam ({txt.strip()[:120]})")
        cases = [
            ("uma raiz de teste feita agora, sem marca", [rt, rb], keys, "root-active"),
            ("uma raiz que diz TEST", [ra, rtm], keys, "o titular diz que não é de produção"),
            ("a raiz A de staging do SDK", [staging], keys, "staging-root-a"),
            ("a chave de ordens ativa de staging do SDK", [ra, rb], [staging_keys[0], keys[1], keys[2]],
             "staging-order-active"),
            ("a chave de ordens de reserva de staging do SDK", [ra, rb], [keys[0], staging_keys[1], keys[2]],
             "staging-order-backup"),
            ("a chave de continuidade de staging do SDK", [ra, rb], [keys[0], keys[1], staging_keys[2]],
             "staging-order-continuity"),
            ("uma raiz só", [ra], keys, "1 certificado"),
            ("uma raiz P-384", [ra, r384], keys, "não é ECDSA P-256"),
            ("uma chave de ordens de teste", [ra, rb], [keys[0], kt, keys[2]], "order-backup"),
            ("sem a chave de continuidade", [ra, rb], [keys[0], keys[1], None], "order-continuity.pub.pem"),
            ("uma chave de ordens P-384", [ra, rb], [k384, keys[1], keys[2]], "não é ECDSA P-256"),
        ]
        for i, (what, rs, ks, needle) in enumerate(cases):
            dd = release_dir(tmp, f"c{i}", rs, ks)
            rc, txt = configure_release(dd, pins, os.path.join(tmp, f"oc{i}"))
            check(rc == 1 and needle in txt, f"release: {what}, recusa ({needle!r} na mensagem)")
            check(not os.path.exists(os.path.join(tmp, f"oc{i}", "devui_trust_gen.h")),
                  f"release: {what}, nenhum cabeçalho escrito")
        # two equal order keys, and an order key that is a root's key, pinned as such: the rule, not the pins
        rkey = os.path.join(g, "rootkey.pub.pem")
        openssl("pkey", "-in", os.path.join(g, "prod-a.key"), "-pubout", "-out", rkey)
        for what, ks, needle in [("duas chaves de ordens iguais", [keys[0], keys[0], keys[2]], "repetida"),
                                 ("a chave de uma raiz como chave de ordens", [rkey, keys[1], keys[2]],
                                  "separadas das da CA")]:
            p2 = os.path.join(tmp, "pins2")
            write(p2, root_pins(ra, rb)
                  + "".join(f"{r} {point_sha(k)}\n" for r, k in zip(devui_trust.ROLES_KEYS, ks)) + owner_pin)
            dd = release_dir(tmp, "d" + str(len(what)), [ra, rb], ks)
            rc, txt = configure_release(dd, p2, os.path.join(tmp, "od"))
            check(rc == 1 and needle in txt, f"release: {what}, recusa mesmo fixada")
        # a staging order key of the SDK pinned as production by mistake: still refused, by its name (the fingerprint
        # of trust/nonproduction.sha256), not only for lacking a pin
        for i, role in enumerate(devui_trust.ROLES_KEYS):
            ks = list(keys)
            ks[i] = staging_keys[i]
            p2 = os.path.join(tmp, f"pins-stg{i}")
            write(p2, root_pins(ra, rb)
                  + "".join(f"{r} {point_sha(k)}\n" for r, k in zip(devui_trust.ROLES_KEYS, ks)) + owner_pin)
            rc, txt = configure_release(release_dir(tmp, f"stg{i}", [ra, rb], ks), p2, os.path.join(tmp, f"ostg{i}"))
            check(rc == 1 and f"é a staging-{role}" in txt,
                  f"release: a chave {role} de staging do SDK fixada como produção, recusa pelo nome")
        # each root by its two pins: another certificate of the same key fails the certificate's, and a key pinned
        # otherwise fails the key's
        rc, txt = configure_release(release_dir(tmp, "ra2", [ra2, rb], keys), pins, os.path.join(tmp, "ora2"))
        check(rc == 1 and "não é a raiz de produção fixada" in txt and "não é a chave da raiz" not in txt,
              "release: outro certificado com a chave da raiz ativa, recusa pelo hash do certificado")
        pkey = os.path.join(tmp, "pins-rkey")
        write(pkey, read(pins).replace(f"root-active-key {root_key_sha(ra)}", f"root-active-key {root_key_sha(rt)}"))
        rc, txt = configure_release(d, pkey, os.path.join(tmp, "orkey"))
        check(rc == 1 and "não é a chave da raiz de produção" in txt and "não é a raiz de produção fixada" not in txt,
              "release: a raiz ativa certa com outra chave fixada, recusa pelo pin da chave")
        pnokey = os.path.join(tmp, "pins-nokey")
        write(pnokey, read(pins).replace(f"root-backup-key {root_key_sha(rb)}\n", ""))
        rc, txt = configure_release(d, pnokey, os.path.join(tmp, "onokey"))
        check(rc == 1 and "falta root-backup-key" in txt, "release: pins sem a chave da raiz de reserva, recusa")
        key_pins = "".join(f"{r} {point_sha(k)}\n" for r, k in zip(devui_trust.ROLES_KEYS, keys))
        # the same root twice, pinned as both
        p3 = os.path.join(tmp, "pins3")
        write(p3, root_pins(ra, ra) + key_pins + owner_pin)
        rc, txt = configure_release(release_dir(tmp, "rr", [ra, ra], keys), p3, os.path.join(tmp, "orr"))
        check(rc == 1 and "raiz repetida" in txt, "release: a mesma raiz duas vezes, recusa mesmo fixada")
        # an order key off the curve (its last byte changed), pinned as such
        spki = devui_trust.pem_blocks(read(keys[2]))[0][1]
        off = spki[:-1] + bytes([spki[-1] ^ 1])
        koff = os.path.join(g, "order-off.pub.pem")
        write(koff, devui_trust.to_pem("PUBLIC KEY", off))
        p4 = os.path.join(tmp, "pins4")
        write(p4, read(pins).replace(point_sha(keys[2]), hashlib.sha256(off[-65:]).hexdigest()))
        rc, txt = configure_release(release_dir(tmp, "off", [ra, rb], [keys[0], keys[1], koff]), p4,
                                    os.path.join(tmp, "ooff"))
        check(rc == 1 and "não está na curva" in txt, "release: uma chave de ordens fora da curva, recusa mesmo fixada")
        # trust/production.sha256 with odd lines: refused, never read loosely
        good, ra_line = read(pins), f"root-active {cert_sha(ra)}"
        for what, text, needle in [
            ("o hash em maiúsculas", good.replace(cert_sha(ra), cert_sha(ra).upper()), "esperava '<nome>"),
            ("um hash curto", good.replace(cert_sha(ra), cert_sha(ra)[:63]), "esperava '<nome>"),
            ("um campo a mais", good.replace(ra_line, ra_line + " extra"), "esperava '<nome>"),
            ("um nome repetido, com o mesmo valor", good + ra_line + "\n", "root-active repetido"),
            ("um nome desconhecido", good + f"root-extra {cert_sha(rt)}\n", "nomes desconhecidos"),
        ]:
            p5 = os.path.join(tmp, "pins5")
            write(p5, text)
            rc, txt = configure_release(d, p5, os.path.join(tmp, "op5"))
            check(rc == 1 and needle in txt, f"release: pins com {what}, recusa ({needle!r})")

        # ---- dev and endpoint
        od = os.path.join(tmp, "out-dev")
        test_roots = os.path.join(tmp, "test-roots.pem")
        write(test_roots, read(rtm) + read(staging))  # the test main/ca.pem repeated the staging roots
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--test-roots", test_roots,
                      "--pins", pins, "--nonprod", os.path.join(TRUST, "nonproduction.sha256"), "--out", od)
        exp_dev = json.loads(read(os.path.join(od, "devui_trust_expect.json"))) if rc == 0 else {}
        check(rc == 0 and len(exp_dev.get("roots", [])) == 3, "dev: staging do SDK e a raiz de teste, sem repetir")
        # the owner keys (F3 T4.6): the SDK's staging one beside the staging order keys; one that is an order key, no
        sdir = os.path.join(TRUST, "staging")
        ow = os.path.join(tmp, "out-owner")
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--order-keys", sdir,
                      "--pins", pins, "--out", ow)
        exp_ow = json.loads(read(os.path.join(ow, "devui_trust_expect.json"))) if rc == 0 else {}
        check(rc == 0 and exp_ow.get("owner_keys") == [point_sha(os.path.join(sdir, "owner.pub.pem"))]
              and "1 chave(s) de posse" in txt, f"dev: a chave de posse de staging junto das de ordens ({txt.strip()[-80:]})")
        kdo = os.path.join(tmp, "owner-is-order")
        os.makedirs(kdo)
        for role in devui_trust.ROLES_KEYS:
            shutil.copy(os.path.join(sdir, devui_trust.KEY_FILES[role]), os.path.join(kdo, devui_trust.KEY_FILES[role]))
        shutil.copy(os.path.join(sdir, devui_trust.KEY_FILES["order-backup"]), os.path.join(kdo, "owner.pub.pem"))
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--order-keys", kdo,
                      "--out", os.path.join(tmp, "o-ow"))
        check(rc == 1 and "chave de posse é uma chave de ordens" in txt, "dev: a chave de posse que é de ordens, recusa")
        bad = os.path.join(tmp, "bad-test.pem")
        write(bad, read(ra))
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--test-roots", bad,
                      "--pins", pins, "--out", os.path.join(tmp, "o3"))
        check(rc == 1 and "root-active de produção" in txt, "dev: uma raiz de produção entre as de teste, recusa")
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--test-roots", ra2,
                      "--pins", pins, "--out", os.path.join(tmp, "o9"))
        check(rc == 1 and "chave root-active-key de produção" in txt,
              "dev: outro certificado com a chave da raiz de produção, recusa pelo pin da chave")
        # a root in bytes that mbedTLS reads as the same certificate but that hash differently: a byte after it, or the
        # outer length in a longer form than DER allows; refused as unreadable, not trusted. The production root is
        # also refused by its key's pin, so the reason is checked; and a test root, which no pin refuses, must fall too
        for who, src in [("de produção", ra), ("de teste", rtm)]:
            c0 = devui_trust.load_certs(src, "t")[0].der
            _, val, end = devui_trust.der(c0)
            long_form = c0[:1] + bytes([0x83]) + len(val).to_bytes(3, "big") + c0[end - len(val):]
            for i, (what, blob) in enumerate([("com um byte depois", c0 + b"\0"),
                                              ("com o comprimento externo fora da forma DER", long_form)]):
                tag = os.path.splitext(os.path.basename(src))[0]
                f = os.path.join(tmp, f"disguised-{tag}-{i}.pem")
                write(f, devui_trust.to_pem("CERTIFICATE", blob))
                o = os.path.join(tmp, f"o8-{tag}-{i}")
                rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--test-roots", f, "--pins",
                              pins, "--nonprod", os.path.join(TRUST, "nonproduction.sha256"), "--out", o)
                check(rc == 1 and "certificado ilegível" in txt
                      and not os.path.exists(os.path.join(o, "devui_trust_gen.h")),
                      f"dev: a raiz {who} {what} (o mbedTLS a lê igual), recusa por ilegível")
        kd = os.path.join(tmp, "dev-keys")
        os.makedirs(kd)
        for role, k in zip(devui_trust.ROLES_KEYS, keys):
            shutil.copy(k, os.path.join(kd, devui_trust.KEY_FILES[role]))
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--order-keys", kd,
                      "--pins", pins, "--out", os.path.join(tmp, "o4"))
        check(rc == 1 and "order-active de produção" in txt, "dev: uma chave de ordens de produção, recusa")
        rc, txt = run("configure", "--profile", "endpoint", "--roots", rtm, "--out", os.path.join(tmp, "o5"))
        check(rc == 0, "endpoint: as raízes do arquivo, quaisquer, passam")
        rc, txt = run("configure", "--profile", "endpoint", "--roots", r384, "--out", os.path.join(tmp, "o7"))
        check(rc == 0, "endpoint: uma raiz P-384 de um self-host passa (só o release exige P-256)")
        rc, txt = run("configure", "--profile", "endpoint", "--roots", os.path.join(g, "prod-a.key"),
                      "--out", os.path.join(tmp, "o6"))
        check(rc == 1 and "não são certificados" in txt, "endpoint: um arquivo sem certificado (uma chave), recusa")
        # the endpoint with the production's roots is a release (answer 24 of 26/10): the pinned order keys and owner
        # key, as tools/pack_arduino.py's package; without the owner key, or with another, refused; with both, it passes
        nonprod_f = os.path.join(TRUST, "nonproduction.sha256")
        ek = os.path.join(tmp, "ep-keys")
        os.makedirs(ek)
        for role, k in zip(devui_trust.ROLES_KEYS, keys):
            shutil.copy(k, os.path.join(ek, devui_trust.KEY_FILES[role]))
        prod_roots = os.path.join(tmp, "ep-prod.pem")
        write(prod_roots, read(ra) + read(rb))
        rc, txt = run("configure", "--profile", "endpoint", "--roots", prod_roots, "--order-keys", ek, "--pins", pins,
                      "--nonprod", nonprod_f, "--out", os.path.join(tmp, "o-ep1"))
        check(rc == 1 and "sem a chave de posse de produção" in txt
              and not os.path.exists(os.path.join(tmp, "o-ep1", "devui_trust_gen.h")),
              f"endpoint: raízes de produção sem a chave de posse, recusa ({txt.strip()[:100]})")
        shutil.copy(kow, os.path.join(ek, "owner.pub.pem"))
        rc, txt = run("configure", "--profile", "endpoint", "--roots", prod_roots, "--order-keys", ek, "--pins", pins,
                      "--nonprod", nonprod_f, "--out", os.path.join(tmp, "o-ep2"))
        check(rc == 1 and "chave de posse owner" in txt and "não é a de produção" in txt,
              f"endpoint: raízes de produção com outra chave de posse, recusa ({txt.strip()[:100]})")
        shutil.copy(OWNER[0], os.path.join(ek, "owner.pub.pem"))
        rc, txt = run("configure", "--profile", "endpoint", "--roots", prod_roots, "--order-keys", ek, "--pins", pins,
                      "--nonprod", nonprod_f, "--out", os.path.join(tmp, "o-ep3"))
        check(rc == 0, f"endpoint: raízes de produção com as chaves fixadas passam ({txt.strip()[:100]})")
        rc, txt = run("configure", "--profile", "endpoint", "--roots", prod_roots, "--order-keys", sdir, "--pins", pins,
                      "--nonprod", nonprod_f, "--out", os.path.join(tmp, "o-ep4"))
        check(rc == 1 and "chave de ordens order-active" in txt and "chave de posse owner" in txt,
              "endpoint: raízes de produção com as chaves de staging, recusa as de ordens e a de posse")
        rc, txt = run("configure", "--profile", "endpoint", "--roots", rtm, "--pins", pins, "--nonprod", nonprod_f,
                      "--out", os.path.join(tmp, "o-ep5"))
        check(rc == 0, "endpoint: com os pins, as raízes de teste seguem sem chave nenhuma (teste, self-host)")

        # ---- the SDK's own files
        # the pins are the hashes of the files of trust/release (the ceremony's, TM.8, 19/11/2026)
        rel = os.path.join(TRUST, "release")
        rcerts = devui_trust.load_certs(os.path.join(rel, "roots.pem"), "r", p256=True)
        want = {"root-active": rcerts[0].sha256, "root-backup": rcerts[1].sha256,
                "root-active-key": hashlib.sha256(rcerts[0].point).hexdigest(),
                "root-backup-key": hashlib.sha256(rcerts[1].point).hexdigest()}
        for r in devui_trust.ROLES_KEYS:
            want[r] = point_sha(os.path.join(rel, devui_trust.KEY_FILES[r]))
        want["owner"] = point_sha(os.path.join(rel, "owner.pub.pem"))
        check(devui_trust.load_hashes(os.path.join(TRUST, "production.sha256")) == want,
              "SDK: trust/production.sha256 fixa exatamente os arquivos de trust/release (TM.8)")
        nonprod = devui_trust.load_hashes(os.path.join(TRUST, "nonproduction.sha256"))
        check(sorted(nonprod.values()) == sorted([c.sha256 for c in devui_trust.load_certs(staging, "s")]
                                                 + [point_sha(k) for k in staging_keys]),
              "SDK: as impressões de staging conhecidas são as de trust/staging (raízes e chaves de ordens)")
        # the SDK's staging order keys in the development build (decision of 16/10), as DevuiTrust.cmake passes them
        od = os.path.join(tmp, "o-stg")
        rc, txt = run("configure", "--profile", "dev", "--staging-roots", staging, "--order-keys",
                      os.path.join(TRUST, "staging"), "--pins", os.path.join(TRUST, "production.sha256"), "--nonprod",
                      os.path.join(TRUST, "nonproduction.sha256"), "--out", od)
        exp_stg = json.loads(read(os.path.join(od, "devui_trust_expect.json"))) if rc == 0 else {}
        check(rc == 0 and exp_stg.get("order_keys") == [nonprod["staging-" + r] for r in devui_trust.ROLES_KEYS],
              f"dev: as três chaves de ordens de staging do SDK, na ordem ({txt.strip()[:160]})")

        # ---- check-bin, on the image the C compiler makes of the header
        if cc is None:
            check(False, "check-bin: sem compilador C (passe o do ctest), o cabeçalho não foi compilado")
        else:
            # the header says which profile it was written for: compiled in a build whose sdkconfig has another
            # profile (or none), it does not compile
            for what, define in [("dev", "CONFIG_DEVUI_TRUST_DEV"), ("de teste", "CONFIG_DEVUI_ENDPOINT_TEST"),
                                 ("nenhum", None)]:
                check(compile_header(cc, out, tmp, "w", define) != 0,
                      f"cabeçalho: o de release num sdkconfig com o perfil {what}, não compila")
            check(compile_header(cc, out, tmp, "r", "CONFIG_DEVUI_TRUST_RELEASE") == 0,
                  "cabeçalho: o de release num sdkconfig de release compila")
            check(compile_header(cc, od, tmp, "w", "CONFIG_DEVUI_TRUST_RELEASE") != 0,
                  "cabeçalho: o de dev num sdkconfig de release, não compila")
            img = image(cc, out, tmp, "rel", "CONFIG_DEVUI_TRUST_RELEASE")
            exp_path = os.path.join(out, "devui_trust_expect.json")
            rc, txt = run("check-bin", "--profile", "release", "--expect", exp_path, "--pins", pins, img)
            check(rc == 0, f"check-bin: a imagem de release passa ({txt.strip()[:100]})")
            data = open(img, "rb").read()
            j = data.index(devui_trust.MAGIC_KEYS) + 16  # the count of the order keys
            k = j + 4 + 65 + 10  # a byte of the backup key
            for what, mutated, needle in [
                ("um byte da chave de reserva trocado", data[:k] + bytes([data[k] ^ 1]) + data[k + 1:],
                 "chaves de ordens na imagem"),
                ("a contagem de chaves 4", data[:j] + (4).to_bytes(4, "little") + data[j + 4:],
                 "4 chaves de ordens no bloco"),
                ("um caractere da raiz ativa trocado", flip_root(data), "raízes na imagem"),
                ("sem o bloco das raízes", data.replace(devui_trust.MAGIC_ROOTS, b"x" * 16), "0 blocos"),
                ("com dois blocos das chaves", data + data[data.index(devui_trust.MAGIC_KEYS):], "2 blocos"),
                # answer 24 of 26/10: the release image carries the owner key
                ("a contagem de chaves de posse 0", data[:data.index(devui_trust.MAGIC_OWNER) + 16]
                 + (0).to_bytes(4, "little") + data[data.index(devui_trust.MAGIC_OWNER) + 20:],
                 "imagem de release sem chave de posse"),
            ]:
                p = os.path.join(tmp, "m.bin")
                open(p, "wb").write(mutated)
                rc, txt = run("check-bin", "--profile", "release", "--expect", exp_path, "--pins", pins, p)
                check(rc == 1 and needle in txt, f"check-bin: {what}, recusa")
            rc, txt = run("check-bin", "--profile", "release", "--expect", exp_path,
                          "--pins", os.path.join(TRUST, "production.sha256"), img)
            check(rc == 1, "check-bin: a mesma imagem contra os pins do SDK (vazios), recusa")
            # the roots pinned, one order key not: the image is what configure wrote, the pins say otherwise
            pk = os.path.join(tmp, "pins-k")
            write(pk, read(pins).replace(point_sha(keys[1]), point_sha(kt)))
            rc, txt = run("check-bin", "--profile", "release", "--expect", exp_path, "--pins", pk, img)
            check(rc == 1 and "chaves de ordens na imagem" in txt and ": raízes na imagem" not in txt
                  and "chaves das raízes" not in txt,
                  "check-bin: a imagem contra pins com outra chave de reserva, recusa pelas chaves")
            write(pk, read(pins).replace(root_key_sha(rb), root_key_sha(rt)))
            rc, txt = run("check-bin", "--profile", "release", "--expect", exp_path, "--pins", pk, img)
            check(rc == 1 and "chaves das raízes na imagem" in txt and ": raízes na imagem" not in txt,
                  "check-bin: a imagem contra pins com outra chave da raiz de reserva, recusa pela chave da raiz")
            imgd = image(cc, od, tmp, "dev", "CONFIG_DEVUI_TRUST_DEV")
            rc, txt = run("check-bin", "--profile", "dev", "--expect", os.path.join(od, "devui_trust_expect.json"),
                          imgd)
            check(rc == 0, "check-bin: a imagem de dev passa contra o que o configure escreveu")
            rc, txt = run("check-bin", "--profile", "dev", "--expect", exp_path, imgd)
            check(rc == 1, "check-bin: a imagem de dev contra o esperado do release, recusa")
            # the owner key (F3 T4.6): found by hash in the image; a byte of it changed, refused
            imgo = image(cc, ow, tmp, "own", "CONFIG_DEVUI_TRUST_DEV")
            expo = os.path.join(ow, "devui_trust_expect.json")
            rc, txt = run("check-bin", "--profile", "dev", "--expect", expo, imgo)
            check(rc == 0 and "1 de posse" in txt, f"check-bin: a chave de posse na imagem de dev ({txt.strip()[-60:]})")
            data = open(imgo, "rb").read()
            w = data.index(devui_trust.MAGIC_OWNER) + 16 + 4 + 20
            p = os.path.join(tmp, "mo.bin")
            open(p, "wb").write(data[:w] + bytes([data[w] ^ 1]) + data[w + 1:])
            rc, txt = run("check-bin", "--profile", "dev", "--expect", expo, p)
            check(rc == 1 and "chaves de posse na imagem" in txt, "check-bin: um byte da chave de posse trocado, recusa")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"{failures} falha(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
