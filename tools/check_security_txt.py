#!/usr/bin/env python3
"""The conference of a security.txt (RFC 9116; F2 T14.1), the rules of the Rust server's src/security_txt.rs
(thingface-server, until its shutdown, T13.6; the C# serves the hub's docs/security/security.txt as it is, with no
check of its own, so the rules live here now).

    python3 tools/check_security_txt.py [file] [--margin-days N]

Every line a comment, empty or `Name: value` of a known field (one space after the colon, and every line ending in LF
or CRLF, as the ABNF of §4 says); at least one Contact (mailto:, tel: or https://);
exactly one Expires, RFC 3339, after now (plus the margin) and at most 366 days ahead; at most one
Preferred-Languages; no web URI in plain http://. The default file is the SDK's .well-known/security.txt and the
default margin 30 days (proposal), so the check fails a month before the file expires.
Exit code: 0 when valid; 1 with every problem printed.
"""

import datetime
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_FILE = os.path.join(ROOT, ".well-known", "security.txt")
RENEW_BEFORE_DAYS = 30  # proposal: the check fails this many days before Expires
MAX_AHEAD_DAYS = 366  # the RFC recommends less than a year ahead (§2.5.5)
KNOWN = {"acknowledgments", "canonical", "contact", "csaf", "encryption", "expires", "hiring", "policy",
         "preferred-languages"}
NAME = re.compile(r"^[A-Za-z0-9-]+$")
# what a failure of the date says to do (the source is the hub's copy since T13.5 of the Rust shutdown)
RENEW_HINT = (f"renove: um Expires novo, a no máximo {MAX_AHEAD_DAYS} dias (6 meses, por exemplo), o mesmo em "
              "thingface-hub/docs/security/security.txt e thingface-sdk/.well-known/security.txt (um teste do SDK "
              "os confere iguais), levado ao relay pelo tools/sync-vectors.sh do hub; depois publique uma versão do "
              "relay, que serve o arquivo compilado nele")
RFC3339 = re.compile(r"^\d{4}-\d{2}-\d{2}[Tt]\d{2}:\d{2}:\d{2}(\.\d+)?([Zz]|[+-]\d{2}:\d{2})$")


def parse_time(v):
    if not RFC3339.match(v):
        raise ValueError("fora do RFC 3339")
    v = v[:-1] + "+00:00" if v[-1] in "Zz" else v
    return datetime.datetime.fromisoformat(v.replace("t", "T"))


def check(text, now):
    """Returns (fields, errors); fields is a dict with contacts, expires, languages and policies."""
    errors, contacts, expires, languages, policies = [], [], [], [], []
    for n, line in enumerate(text.split("\n"), 1):
        if line.endswith("\r"):
            line = line[:-1]
        if "\r" in line:
            errors.append(f"linha {n}: CR sem LF (§4: eol = [CR] LF): {line!r}")
            continue
        if not line or line.startswith("#"):
            continue
        if ":" not in line:
            errors.append(f"linha {n}: nem comentário nem campo: {line!r}")
            continue
        name, rest = line.split(":", 1)
        name, value = name.lower(), rest.strip()
        if not NAME.match(name):
            errors.append(f"linha {n}: nome de campo inválido: {line!r}")
            continue
        if name not in KNOWN:
            errors.append(f"linha {n}: campo desconhecido {name!r}")
            continue
        if not value:
            errors.append(f"linha {n}: {name} sem valor")
            continue
        if not rest.startswith(" "):
            errors.append(f"linha {n}: {name} sem o espaço depois de ':' (§4: fs SP)")
        if name not in ("expires", "preferred-languages") and value.lower().startswith("http://"):
            errors.append(f"linha {n}: {name} em http://, só https:// (§2.5)")
        if name == "contact":
            if not value.lower().startswith(("mailto:", "tel:", "https://")):
                errors.append(f"linha {n}: Contact sem mailto:, tel: ou https://: {value!r}")
            contacts.append(value)
        elif name == "expires":
            expires.append((n, value))
        elif name == "preferred-languages":
            languages.append(value)
        elif name == "policy":
            policies.append(value)
    if text and not text.endswith("\n"):
        errors.append("a última linha não termina em LF (§4: eol)")
    if not contacts:
        errors.append("nenhum Contact (§2.5.3: obrigatório)")
    if len(languages) > 1:
        errors.append("Preferred-Languages mais de uma vez (§2.5.8)")
    when = None
    if not expires:
        errors.append("nenhum Expires (§2.5.5: obrigatório)")
    elif len(expires) > 1:
        errors.append("Expires mais de uma vez (§2.5.5)")
    else:
        n, v = expires[0]
        try:
            t = parse_time(v)
        except ValueError as e:
            errors.append(f"linha {n}: Expires fora do RFC 3339 ({e}): {v}")
        else:
            if t <= now:
                errors.append(f"linha {n}: Expires vencido: {v}; {RENEW_HINT}")
            elif t > now + datetime.timedelta(days=MAX_AHEAD_DAYS):
                errors.append(f"linha {n}: Expires a mais de {MAX_AHEAD_DAYS} dias: {v}")
            else:
                when = t
    fields = {"contacts": contacts, "expires": when, "languages": languages[-1] if languages else None,
              "policies": policies}
    return fields, errors


def due(text, now, margin=RENEW_BEFORE_DAYS):
    """check() with the margin: a valid file that expires within `margin` days is refused too, with the how-to."""
    fields, errors = check(text, now)
    if not errors and fields["expires"] - now < datetime.timedelta(days=margin):
        left = (fields["expires"] - now).days
        errors.append(f"o Expires ({fields['expires'].isoformat()}) vence em {left} dias, menos de {margin}: "
                      f"{RENEW_HINT}")
    return fields, errors


def main(argv):
    path, margin = DEFAULT_FILE, RENEW_BEFORE_DAYS
    args = list(argv)
    if "--margin-days" in args:
        i = args.index("--margin-days")
        margin = int(args[i + 1])
        del args[i:i + 2]
    if args:
        path = args[0]
    # newline="": the line ends as they are in the bytes (a lone CR is not turned into LF)
    with open(path, encoding="utf-8", newline="") as f:
        text = f.read()
    now = datetime.datetime.now(datetime.timezone.utc)
    fields, errors = due(text, now, margin)
    for e in errors:
        print(f"{path}: {e}")
    if not errors:
        print(f"{path}: válido, vence em {fields['expires'].isoformat()}")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
