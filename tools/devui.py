#!/usr/bin/env python3
"""devui: the publishing CLI (F2 T4.4, DP3 (a)): `pack`, `publish`, `unpublish`, `tables`, `firmware`, `keygen` and
`pubkey`, Python with the standard library only.

Usage:
    devui.py pack <web dir> [<out dir>] [...]       the packer, tools/devui_pack.py, with the same options and output
    devui.py publish <web dir | bundle.dvu> --project-key pk_... [--key-file FILE] [--api URL] [--timeout S]
                     [--oidc-token-file FILE] [--oidc-audience AUD] [--sign-key FILE] [--version V]
                     [--security-version N] [--acoes FILE]
    devui.py unpublish --project-key pk_... [--key-file FILE] [--api URL] [--timeout S]
                     [--oidc-token-file FILE] [--oidc-audience AUD]
    devui.py tables push <tabelas.json> --project-key pk_... [--key-file FILE] [--api URL] [--timeout S]
                     [--oidc-token-file FILE] [--oidc-audience AUD]
    devui.py tables get --project-key pk_... [the same options]
    devui.py fetch push <destinos.json> --project-key pk_... [--key-file FILE] [--api URL] [--timeout S]
    devui.py fetch get --project-key pk_... [the same options]
    devui.py phone push <celular.json> --project-key pk_... [--key-file FILE] [--api URL] [--timeout S]
    devui.py phone get --project-key pk_... [the same options]
    devui.py phone push|get ... (--app-product ID | --app ID) [--key-file FILE] [--api URL] [--timeout S]
    devui.py contract check <contract.json> [...]                     `schema` is the name of now: the same actions
    devui.py contract gen <contract.json> [...] [--c OUT.h] [--js OUT.js] [--ts OUT.d.ts]
                    [--rust OUT.rs] [--check]
    devui.py contract next <schema.json>                              of a schema (`format` 2)
    devui.py contract push <contract.json> --project-key pk_... [the same options]
    devui.py contract get --project-key pk_... [--name NAME --version V [--out FILE]] [the same options]
    devui.py contract set --name NAME --project-key pk_... [--device ID] [--screen KEY=VALUE] [--history KEY=VALUE]
                     [--defaults] [the same options]
    devui.py firmware publish <app.bin> --chip CHIP --project-key pk_... [--version V] [--security-version N]
                     [--key-id HEX16] [--commit C] [--notes TEXT | --notes-file FILE] [the same options]
    devui.py firmware releases --project-key pk_... [the same options]
    devui.py firmware rollout --release N (--product | --device ID | --devices FILE) --project-key pk_...
                     [--no-phases | --failure-pct P --failure-min N --phase-minutes M] [the same options]
    devui.py firmware status [ROLLOUT] --project-key pk_... [the same options]
    devui.py firmware pause|resume|complete|advance ROLLOUT --project-key pk_... [the same options]
                     (complete: [--no-current])
    devui.py units register --port PORT --project-key pk_... [...]  pre-registers the board in the cable
                     (tools/devui_units.py: its options, its key and its exit code 12)
    devui.py keygen <private key file>             a new Ed25519 signing key (F3 T4.2); prints the public one
    devui.py pubkey <private key file>             the public key of a signing key, to paste in the console

**The signature (F3 T4.1, T4.2; devui.1 spec, thingface-hub §13c.3).** With --sign-key (or the variable DEVUI_SIGN_KEY_FILE),
`publish` writes the canonical manifest of the container (spec §13a: its container_sha256, `product` = the
project_key, `version` = --version) and signs it with the maker's Ed25519 key (tools/devui_sign.py): the 72 bytes of
the signature go in the header Devui-Signature and the manifest in Devui-Manifest, next to the container. The cloud
verifies them with the product's public keys (portal: Desenvolvedor > the product > Chaves de assinatura) and the
bundle gets the seal "assinada"; a key revoked or unknown, or a byte changed after signing, is refused (422
invalid_signature, exit code 5) and nothing changes. The private key never leaves the machine: `devui keygen` writes it
in a file only its owner reads (PKCS#8 PEM, the same as `openssl genpkey -algorithm ed25519`) and prints the public key
for the console. Without --sign-key the publication goes unsigned, as in the F2, while the product does not demand a
signature (F3 T4.3).

**The ceilings by plan (F3 T4.5; thingface-server-cs Publicacao/Publish.cs).** Unsigned, the container has at most
512 KiB, the same as a device's upload, in every plan. Signed (--sign-key), the plan of the product's account gives
more: 1 MiB in the Maker, 2 MiB in the Profissional, 4 MiB in the Fabricante (the Grátis keeps 512 KiB). Here only the
biggest, 4 MiB, is held (and 16 MiB decompressed); the cloud holds the plan's and its 413 says both ceilings of the
plan, which this CLI repeats (exit code 5).

**The lock and the security version (F3 T4.3, T4.4; spec §13c.5).** A product its administrator locked takes only
signed publications: an unsigned one is refused (409 product_locked, exit code 5). --security-version N (with
--sign-key; an integer from 0 to 4294967295) writes "security_version": N in the signed manifest; the cloud keeps the
highest one each product took and refuses a signed publication below it (409 security_version_rollback, exit code 5,
saying the product's version): an old interface, signed and valid, does not come back.

**The named actions (F3 B18 etapa 3; docs/api-de-dispositivos.md, "Ações com nome").** --acoes FILE, or without it
the acoes.json beside the web folder (with a folder as the source), goes in the manifest as "acoes", checked by the
packer's rules (devui_pack.check_acoes: a bad list is exit code 2, naming the action and the field, nothing sent).
Signed, the manifest goes in Devui-Manifest as always; unsigned, with actions, Devui-Manifest goes alone (the cloud
reads the actions from it; without actions nothing changes). The actions reach the cloud only this way (decision
C7): a device never sends its manifest, so a firmware only flashed, never published, has none. The 201 lists the names
the cloud kept, and a publication that does not list them (a cloud of before the actions) is exit code 1. Packing the
firmware with the same acoes.json, --product = the project_key and --version embeds the very same manifest.

`publish` packs the folder in memory (the packer's own pack(), the same container) or reads a container already
packed, and sends it to the cloud's API: POST <api>/v1/products/<project_key>/bundle, with the product's publication
key as `Authorization: Bearer bwk_...` (thingface-server-cs, Publicacao/Publish.cs, F2 T4.3). The bundle becomes the
UI of every device of the product; since the P84 no board takes it off the air by announcing a new hash (the Q19 of
before): the product's Interface setting decides (in the cloud, only the publication; on the device, the publication
before each board's own bundle), and the maker unpublishes on the product's page.

**The firmware a publication asks for (P2 of thingface-hub's Produto de Aplicação, 23/12/2026).** --min-firmware V
writes "min_firmware": V in the manifest (which then goes even unsigned): only the boards whose FW_VERSION is V or
newer get this publication, and the ones below it keep the newest of the publications before that they meet; the cloud
keeps those in use beside it, and the 201 lists them ("older"). A publication without it is for every board, as always,
and ends the older ones. While more than one is in use, a new one only adds: an action of an older publication missing
or changed in it is refused (409 action_in_use, exit code 5). Unpublishing goes back to the one before.

**The Produto de Aplicação (thingface-hub docs/propostas/2026-12-22-produto-de-aplicacao.md).** `app` moves the
versions of the interface that several devices of one client share, with the publication key of that Produto de
Aplicação (portal > Produtos > Produtos de Aplicação > Chaves): `app publish SOURCE --app-product ID` reads its devices
from the cloud (GET <api>/v1/app-products/<id>/versions), makes the manifest (--use ALIAS, repeated, for a version that
uses only some of them; --requires ALIAS=V for the lowest firmware of each) and sends the container (POST on the same
route). The version is kept and reaches nobody until `app release N` (POST .../versions/<n>/release): --percent P, a
part of the clients' applications that only grows (100 by default). `app publish --release` does both. `app withdraw N`
takes a version away for good: whoever used it goes back to the newest of the others their devices meet. `app versions`
prints them as JSON. The same exit codes as `publish`.

**Unpublishing (P84, decision 10).** `unpublish` takes the product's publication in force off the air for every
device of the product, as "Despublicar" on the product's page: DELETE <api>/v1/products/<project_key>/bundle, with the
same key (or the OIDC's credential) as `publish`; the cloud answers 200 `{"retired": "<hash>"}`. With the product's
interface in the cloud, its boards have no interface until the next publication; on the device, each one serves its
own firmware's again. No publication in force, or a locked product (its signed publication stays), is 409 (exit code
5, with the reason), and nothing changes.

**The product's tables (P84, T24.4; devui.1 spec, thingface-hub §13k.3).** The simple database's tables are declared
in the product, not in the firmware: `tables push <tabelas.json>` checks the file here by the cloud's rules
(devui_pack.check_tabelas: a list of up to 64 {"table", "fields", "device", "guest"?}, the "device" an object with
the board in its own records, "device", always there (it may be []), and in the account's, "account" (P85); the list
of before, "device": [...], is refused showing the new form; a bad one is exit code 2,
naming the table and the field, and nothing leaves the machine) and sends the list as it is, in JSON: PUT
<api>/v1/products/<project_key>/tables, with the same key (or the OIDC's credential) as `publish`; the cloud answers
`{"version": N}`, the new version of the product's tables, which the owners' accounts take on first use. `tables get`
prints the product's tables in force (GET on the same route) as JSON on the standard output, ready for `tables push`.
The cloud keeps the fields removed from each table with their type: a field removed and created again with another
type, or a field whose type changed, is refused (422, exit code 5, with the reason); a table removed from the list
leaves every owner's account with its records (decision 13). The same exit codes as `publish`.

**The phone's resources (P96; thingface-hub docs/protocol/recursos-1.md §1).** What the product may ask of the people's
phones (notices, alarms, alerts, location, the call for help, Bluetooth), each with what it is for in pt and en, is
declared in the product, not in the firmware nor in the bundle: `phone push <celular.json>` sends {"phone": {...},
"kinds"?: {...}} to PUT <api>/v1/products/<project_key>/phone, whole in place of the one in force: a resource left out
stops on every phone. The cloud checks it (422 invalid_phone with the field) and answers the new version; with "version" in
the file, it refuses when the one in force is another (409 conflict). The first resource of a product may ask the person
who created the key to accept the developer terms in the console first (409 developer_terms_required). `phone get` prints the one in force, ready for
`phone push`. The same key and exit codes as `tables`.

The interface of an application of several devices asks by itself (recursos-1 §6.7), and who publishes it declares for it:
--app-product ID in place of --project-key for a Produto de Aplicação (<api>/v1/app-products/<id>/phone), --app ID for an
application of its own (<api>/v1/apps/<id>/phone), each with its own publication key (there is no OIDC here). Only alarm,
location and ble, and no "kinds": the notice and the alert are the board's, declared in its product. An application that
comes from a Produto de Aplicação declares nothing (409 app_from_product).

**The binary contract of the screen and the history (P95; thingface-hub docs/protocol/contrato-1.md).** `contract
check` says whether the files are valid contracts and, when they are several versions of the same one, whether they
agree (a refusal is exit code 2, with the spec's code, the field and the reason), and prints the hash and the memory
account; `contract gen` writes the firmware's header (--c, of the highest version) and the page's module (--js, with
every version given): tools/devui_contract.py, both offline. With --check, `gen` writes nothing and gives exit code 1
when a file is not what the contracts give now. The other three talk to the cloud with the same key (or the OIDC's
credential) and exit codes as `tables`: `contract push` checks the file here and registers that version, for good (PUT
<api>/v1/products/<project_key>/contracts/<name>/<version>, the file as it is in the body: 201 created, 200 already there;
409 contract_version_taken when that number has another content: raise "version"); `contract get` prints the product's
contracts, or one version's source, ready for `gen` (--out writes it to a file); `contract set` changes the rates in force, of the product or of
one device (--device), with no new firmware (PUT .../contracts/<name>/rates): --screen every=5s, --screen alive=1min,
--history send.time=5min, --history live=false, each repeated as needed. The values given are the whole adjustment, not an
addition to the one before; --defaults leaves none, back to the contract's. The cloud checks them together with
the contract's and the product's (422 with the spec's code).

**The schema, `format` 2 of the same file (thingface-hub docs/protocol/contrato-2.md).** `devui schema` is the new name of
`devui contract`; both take the same actions. The person edits one file (casa.json), and the versions already published
are beside it, frozen, in esquema/<name>.v<N>.json: `push` leaves the copy there, and `check`, `gen` and `push` read them
all, with no need to name them. A version of `format` 1 of the same contract may be there too. The file with the number
of a copy and anything else changed is exit code 2, with nothing written nor sent: `contract next` gives the file the next
number, with no other byte changed. The unit and the label are out of the hash, and even so a published version never
changes, not in one of them: the cloud refuses it (409), and so does the CLI, before. Only how the same thing is written may
be another: the spaces, the order of the keys, a default in full. `check` adds the sizes of the requests, replies and
actions; `gen` writes --js and --ts, the module and its types, with every version, and, of the highest one, the code of the
board: --c (casa.h, in C and C++) and --rust (casa.rs: tools/devui_contract_rust.py). A cloud that does not take
the `format` 2 yet refuses the `push` (exit code 5), and no copy is left.

**The product's firmware (OTA, T38.5; D-OTA20 of thingface-hub's OTA proposal).** With the same key (or the OIDC's
credential) and no second factor, `firmware publish <app.bin> --chip CHIP` sends the raw app image (the IDF's
build/<project>.bin or the Arduino's .bin, never the merged one; at most 6 MB, the cloud's ceiling; the first
byte 0xE9, checked here) to POST <api>/v1/products/<project_key>/firmware/releases?chip=..&version=..
&security_version=..&key_id=..&commit=.. (thingface-server-cs Firmware/FirmwareV1.cs and Releases.cs): the cloud checks
the image's header and chip, demands the security_version at the product's floor or above (the floor is the default),
signs the envelope with the product's firmware key and keeps it as the next release, answering 201 with it. --version
is required for the ESP8266 (its image carries none); on the IDF, when given, it must be the image's. --key-id signs
with an older firmware key of the product: the transition release after rotating the key, which carries the new public
key to the boards. --notes TEXT or --notes-file FILE (UTF-8; not both) are the release notes (D-OTA34): plain text, up to
2000 characters and 4000 bytes of UTF-8, no control character but the line break and the tab, sent as `notes` in the
query; the cloud keeps them with the release (never in the signed envelope: the board does not see them) and shows them
in the portal, in the owner's app and in the owner's update e-mails, always as text. `firmware rollout --release N`
opens the rollout of a release (one open per product): the whole
product (--product, the boards arriving later included), one board (--device ID) or a list (--devices FILE, one id a
line, # comments, up to 1000; `-` reads the standard input). A list or the whole product goes in phases by default
(D-OTA28: 1 % -> 10 % -> 100 % of the boards, each phase open at least --phase-minutes, default 60, and the automatic
stop that pauses the rollout, and mails the product's administrators, when more than --failure-pct %, default 5, of
the boards of the open phases failed or reverted, with --failure-min boards or more, default 3); --no-phases sends it
to every board at once (`phased: false`). A release of the ESP8266 (no automatic rollback) goes to more than one board
only after it was applied on a pilot board (a rollout to one --device): the cloud's 409 pilot_required says so.
`firmware status` lists the product's rollouts, and `firmware status ROLLOUT` shows one with the state of every board
(every page, joined); the summary says the phase and why a rollout is paused (by hand, or the automatic stop with its
rate). `firmware pause`, `resume` and `complete` move it (a paused one only stops new offers: a download already taken
goes to its end; resuming after the automatic stop accepts the failures so far; a rollout to the whole product that is
completed becomes the product's current version, which the boards that arrive later get, unless --no-current or the
automatic stop says otherwise), and `firmware advance` opens the
next phase by hand (D-OTA32: when the boards of the open phase stay off), with no wait. Each prints the
cloud's JSON on the standard output, for a CI to read (the release's number, the rollout's id), and a summary on the
error output. Publishing and moving a rollout want a key created by an administrator of the product (a developer's of
an organization only reads: 403, exit code 11), in a paid plan (the Grátis is 403 too). A bad local input (a file
that is not an app image, the ESP8266 with no --version, a bad id in the list) is exit code 2, and nothing is sent.

The key never goes on the command line (a process list shows it to every user of the machine): it comes from
--key-file (a file with the key alone; `-` reads it from the standard input) or, without it, from the environment
variable DEVUI_PUBLISH_KEY. An argument that looks like a key is refused before anything else, without echoing it.
The key is created in the portal: Desenvolvedor > the product > Chaves de publicação.

**The OIDC of the CI (F2 T4.5, scope §6.10): publishing with no secret kept.** With no key (neither --key-file nor
DEVUI_PUBLISH_KEY: a key, when there is one, always comes first), `publish` takes the CI's OIDC token and exchanges it
for a credential of 15 minutes that only publishes in that product: POST <api>/v1/products/<project_key>/oidc with
`Authorization: Bearer <OIDC token>` answers 201 `{credential, expires_at, product}`, the credential being a
publication key (bwk_...) that the route above takes as it takes a key (thingface-server-cs, Publicacao/Exchange.cs).
The token
comes from --oidc-token-file (`-` reads the standard input) or DEVUI_OIDC_TOKEN (another CI: GitLab's `id_tokens`,
for instance), or else is asked of the GitHub Actions when its variables ACTIONS_ID_TOKEN_REQUEST_URL and
ACTIONS_ID_TOKEN_REQUEST_TOKEN are there (the job's `permissions: id-token: write`): GET <that URL>&audience=<aud>
with `Authorization: bearer <that token>`, answering `{"value": "<OIDC token>"}`. The audience is --oidc-audience,
or DEVUI_OIDC_AUDIENCE, or the server's documented default (thingface.example.toml, [accounts.oidc] audience). Like
the key, the OIDC token never goes on the command line; neither token nor the credential ever goes into a message.
The token is spent in the exchange (the cloud takes each one once), so the exchange comes only after the folder is
packed. The cloud takes it only from an issuer of its list and when one of the product's relations of trust (the
product's page in the portal: repository, branch, the repository's id) matches it; production takes no issuer until
the DP2, and the route answers 404.

The default API is production's (https://api.thingface.com, decision of 16/10); --api points elsewhere. Plain
http is accepted only for a loopback host (tests, a local server): anything else would send the key in the clear.
Redirects are never followed (the key would go along to wherever they point).

The request carries its own User-Agent, `devui-cli/<version> (...)`: the edge refuses Python's default one with
403/1010 (scope §17, the lesson of the .apk).

Exit codes (the same for every OS, so a CI can branch on them):
    0  published (the hash the cloud answered is the container's SHA-256)
    1  unexpected: an answer outside the contract (403 of the edge, 404 of a wrong --api, another hash...); in
       `contract gen --check`, a generated file out of date
    2  wrong usage, or a folder or container that breaks the rules (the packer's code)
    3  no key, or a text that is not a key: nothing was sent
    4  key refused by the cloud (401: wrong, of another product, expired, revoked, or the account suspended)
    5  bundle refused by the cloud (413 too large, 422 invalid, with the reason; 409 a locked product with no
       signature, or a security version below the product's)
    6  bundle blocked by the administration (451)
    7  the account's publications of the day are over (429; Retry-After says when)
    8  network: no connection, TLS, time out
    9  the cloud is unavailable (503; Retry-After, when it says one)
   10  the cloud takes no OIDC token (404 of the exchange: the OIDC off in that server, or a wrong --api)
   11  `firmware`: refused by the product's permission or plan (403: the key's author is not the product's
       administrator, or the account is on the Grátis); the firmware's other refusals (400, 409, 413: the image, the
       version, the floor, the key, one rollout open, a release no longer kept, boards of another product, a
       rollout or release that does not exist) are 5

With the OIDC, the exchange's answers take the same codes: 401 is 4 (no relation of trust matches the token, or a
token already used, expired, of an issuer not taken, a wrong project_key, or the account suspended), 429 is 7 (the
exchanges' limit, with Retry-After), 503 is 9. A token the CI does not give (the GitHub's answer not 200, or with no
token) is 3: nothing was sent to the cloud.
"""

import argparse
import base64
import contextlib
import email.utils
import hashlib
import http.client
import ipaddress
import json
import os
import platform
import re
import shlex
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import devui_contract  # noqa: E402
import devui_contract_rust  # noqa: E402
import devui_pack  # noqa: E402
import devui_sign  # noqa: E402

# The SDK's version (core/include/devui/devui_version.h; tests/test_devui_cli.py keeps them equal)
VERSION = "1.35.0"
USER_AGENT = (f"devui-cli/{VERSION} (python/{platform.python_version()}; {sys.platform}; "
              "+https://github.com/thingface-com/thingface-sdk)")
DEFAULT_API = "https://api.thingface.com"
KEY_ENV = "DEVUI_PUBLISH_KEY"
# The key's text, as the server parses it (thingface-server-cs ThingFace.Formats/ApiKeys.cs: Prefix, IdLen,
# SecretLen): bwk_, the id in 26 characters of lowercase base32, _, and 256 bits in URL-safe base64 with no padding
# (43 characters)
KEY_FORMAT = re.compile(r"bwk_[a-z2-7]{26}_[A-Za-z0-9_-]{43}")
KEY_LOOKALIKE = re.compile(r"(?:bwk|tfu)_[A-Za-z0-9_-]{8,}")  # tfu_: the pre-registration key (devui_units.py)
DVU1_MAGIC = b"DVU1"
SIGN_KEY_ENV = "DEVUI_SIGN_KEY_FILE"
OIDC_TOKEN_ENV = "DEVUI_OIDC_TOKEN"
OIDC_AUDIENCE_ENV = "DEVUI_OIDC_AUDIENCE"
# thingface-hub deploy/vps/servicos.toml, [accounts.oidc] audience: the `aud` the cloud wants in every token
DEFAULT_AUDIENCE = "https://api.thingface.com"
GITHUB_URL_ENV = "ACTIONS_ID_TOKEN_REQUEST_URL"
GITHUB_TOKEN_ENV = "ACTIONS_ID_TOKEN_REQUEST_TOKEN"
# A JWT (header.payload.signature in base64url); the header of every one starts with {" , eyJ in base64
OIDC_FORMAT = re.compile(r"[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+")
OIDC_LOOKALIKE = re.compile(r"eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}")
MAX_OIDC_TOKEN = 16 * 1024

(OK, UNEXPECTED, USAGE, NO_KEY, KEY_REFUSED, BUNDLE_REFUSED, BLOCKED, DAILY_LIMIT, NETWORK, UNAVAILABLE,
 OIDC_UNAVAILABLE) = range(11)
# The firmware (T38.5): the cloud's 403 (the key's author is not the product's administrator, or the account's plan)
FORBIDDEN = 11


class Fail(Exception):
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


def say(msg, cmd="publish"):
    print(f"devui {cmd}: {msg}", file=sys.stderr)


def read_key(key_file, required=True, place="em Desenvolvedor > o produto > Chaves de publicação"):
    """The key's text from --key-file (or `-`, the standard input) or from DEVUI_PUBLISH_KEY; Fail(NO_KEY) with a text
    that is not a key, and without one (None instead when not required: the OIDC may take its place). `place` is where the
    portal creates it. The key itself never goes into a message."""
    if key_file is not None:
        where = "a entrada padrão" if key_file == "-" else key_file
        try:
            if key_file == "-":
                text = sys.stdin.read()
            else:
                with open(key_file, encoding="utf-8") as f:
                    text = f.read()
        except (OSError, UnicodeDecodeError) as e:
            raise Fail(NO_KEY, f"não consegui ler a chave de {where}: {e.__class__.__name__}")
    else:
        where = f"a variável {KEY_ENV}"
        text = os.environ.get(KEY_ENV)
        if (text is None or not text.strip()) and not required:
            return None
        if text is None or not text.strip():
            raise Fail(NO_KEY, f"sem a chave de publicação: ponha-a na variável de ambiente {KEY_ENV} ou num arquivo "
                               "indicado por --key-file (nunca na linha de comando); a chave é criada no portal, "
                               f"{place}")
    key = text.strip()
    if not KEY_FORMAT.fullmatch(key):
        raise Fail(NO_KEY, f"{where} não traz uma chave de publicação (bwk_ seguido do id e do segredo, sozinha, "
                           "sem espaços nem outras linhas); nada foi enviado")
    return key


def api_url(api, project_key, route="bundle"):
    """The route of T4.3 (or, with route="oidc", the exchange of T4.5) under --api; plain http only for a loopback host
    (the key would cross the network in the clear)."""
    u = urllib.parse.urlsplit(api)
    if u.scheme not in ("https", "http") or not u.hostname:
        raise Fail(USAGE, f"--api precisa ser uma URL https:// (recebi {api!r})")
    if u.query or u.fragment or u.username or u.password:
        raise Fail(USAGE, "--api não leva consulta, fragmento nem usuário na URL")
    if u.scheme == "http" and not is_loopback(u.hostname):
        raise Fail(USAGE, f"--api com http:// só para um endereço local (127.0.0.1, ::1, localhost): a chave iria sem "
                          f"cifra até {u.hostname}; use https://")
    if not project_key or not re.fullmatch(r"[A-Za-z0-9_-]{1,128}", project_key):
        raise Fail(USAGE, "--project-key é o project_key do produto (pk_..., na área do desenvolvedor do portal)")
    return api.rstrip("/") + "/v1/products/" + urllib.parse.quote(project_key, safe="") + "/" + route


def api_base(api):
    """--api, checked as api_url does, for the routes that are not of a product."""
    return api_url(api, "x").rsplit("/v1/products/", 1)[0]


def is_loopback(host):
    if host == "localhost":
        return True
    try:
        return ipaddress.ip_address(host).is_loopback
    except ValueError:
        return False


def load_container(source, signed=False):
    """(container, number of files): the folder packed in memory by the packer, or a DVU1 container read as it is.
    signed: the ceilings of a signed publication (F3 T4.5, up to 4 MiB; the cloud holds the plan's)."""
    if os.path.isdir(source):
        try:
            container, files = devui_pack.pack(source, signed=signed)
        except devui_pack.PackError as e:
            raise Fail(USAGE, f"a pasta não pode ser empacotada: {e}")
        raw = sum(r for _, r, _ in files)
        print(f"devui publish: {len(files)} arquivos, {raw} B -> {len(container)} B no contêiner")
        return container, len(files)
    try:
        with open(source, "rb") as f:
            container = f.read((devui_pack.MAX_SIGNED_CONTAINER if signed else devui_pack.MAX_CONTAINER) + 1)
    except OSError as e:
        raise Fail(USAGE, f"não consegui ler {source}: {e.strerror or e}")
    if container[:4] != DVU1_MAGIC or len(container) < 8:
        raise Fail(USAGE, f"{source} não é uma pasta nem um contêiner DVU1 (o bundle.dvu do pack)")
    try:
        devui_pack.check_container(len(container), signed)
    except devui_pack.PackError as e:
        raise Fail(USAGE, str(e))
    return container, int.from_bytes(container[4:6], "little")


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None  # the 3xx comes back as an HTTPError: the key never follows it


def retry_after(headers):
    """Seconds of Retry-After (a number or an HTTP date), or None."""
    v = (headers.get("Retry-After") or "").strip() if headers else ""
    if not v:
        return None
    if v.isdigit():
        return int(v)
    try:
        return max(0, int(email.utils.parsedate_to_datetime(v).timestamp() - time.time()))
    except (TypeError, ValueError, OverflowError):
        return None


def wait_text(secs):
    if secs is None:
        return ""
    h, rest = divmod(secs, 3600)
    m, s = divmod(rest, 60)
    parts = [f"{h} h"] if h else []
    if m:
        parts.append(f"{m} min")
    if s and not h:
        parts.append(f"{s} s")
    return f"; tente de novo em {' '.join(parts) or '0 s'} (Retry-After: {secs} s)"


def body_json(raw):
    try:
        v = json.loads(raw.decode("utf-8"))
        return v if isinstance(v, dict) else {}
    except (UnicodeDecodeError, ValueError):
        return {}


def answer(status, headers, raw, container, signed_by=None, acoes=None):
    """The exit code and the message of the cloud's answer (thingface-server-cs Publicacao/Publish.cs); signed_by is
    the fingerprint (hex) of the key that signed, when it did; acoes, the names of the actions the manifest sent
    declares (B18 etapa 3)."""
    v = body_json(raw)
    err = v.get("error")
    if status in (200, 201):
        want = hashlib.sha256(container).hexdigest()
        if v.get("hash") != want:
            raise Fail(UNEXPECTED, f"a nuvem aceitou, mas respondeu o hash {str(v.get('hash'))[:64]!r}, não o do "
                                   f"contêiner enviado ({want}); confira no portal o que está em vigor")
        seal = ""
        if signed_by is not None:
            # a cloud that does not know the signature ignores its headers and publishes it unsigned: said, not hidden
            if v.get("signed") is not True or v.get("signing_key") != signed_by:
                raise Fail(UNEXPECTED, "a nuvem publicou, mas sem conferir a assinatura (a resposta não diz "
                                       f"\"assinada\" pela chave {signed_by}): ela ainda não verifica assinaturas, ou "
                                       "o --api aponta para outro servidor; confira no portal")
            seal = f", assinada pela chave {signed_by}"
        if acoes and v.get("acoes") != acoes:
            # a cloud of before the B18 etapa 3 takes a signed manifest and drops its actions: said, not hidden
            raise Fail(UNEXPECTED, "a nuvem publicou, mas não guardou as ações com nome do manifesto (a resposta não "
                                   f"lista {', '.join(acoes)}): ela ainda não conhece as ações, ou o --api aponta "
                                   "para outro servidor; confira no portal")
        if acoes:
            seal += f", com {len(acoes)} {'ação' if len(acoes) == 1 else 'ações'} ({', '.join(acoes)})"
        return f"publicado: hash {want}, {v.get('files')} arquivos{seal}; é a interface dos dispositivos do produto, " \
               "até você despublicar"
    wait = retry_after(headers)
    if status == 401:
        raise Fail(KEY_REFUSED, "chave recusada (401): não é deste produto, venceu, foi revogada, está errada ou a "
                                "conta está suspensa; nada mudou na nuvem")
    if status == 413 or err == "too_large":
        # the cloud of the F3 T4.5 says the ceiling that applied and both of the plan; an older one says none
        most, unsigned, signed = (v.get(k) for k in ("max", "unsigned_max", "signed_max"))
        if not isinstance(most, int):
            most = devui_pack.MAX_CONTAINER
        plan = ""
        if isinstance(unsigned, int) and isinstance(signed, int):
            plan = f"; o plano da conta aceita {unsigned} B sem assinatura e {signed} B assinado"
            if signed > unsigned and signed_by is None:
                plan += " (publique com --sign-key)"
        raise Fail(BUNDLE_REFUSED, f"bundle grande demais para a nuvem (413: acima de {most} B, descomprimido acima "
                                   f"do teto, ou scripts inline demais para a CSP){plan}; nada mudou na nuvem")
    if status == 422:
        why = v.get("why")
        why = f": {why}" if isinstance(why, str) and why else ""
        what = {"invalid_signature": "assinatura recusada", "invalid_manifest": "manifesto recusado"}.get(
            err, "bundle recusado")
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem (422){why}; nada mudou na nuvem")
    if status == 409 and err == "product_locked":
        raise Fail(BUNDLE_REFUSED, "o produto está travado (409): a nuvem só aceita publicação assinada; publique "
                                   "com --sign-key; nada mudou na nuvem")
    if status == 409 and err == "action_in_use":
        raise Fail(BUNDLE_REFUSED, f"a ação {v.get('action')!r} é de uma publicação ainda em uso e falta (ou mudou) nesta "
                                   "(409): enquanto as duas convivem, a nova só acrescenta; nada mudou na nuvem")
    if status == 409 and err == "too_many_versions":
        raise Fail(BUNDLE_REFUSED, f"o produto já tem {v.get('max')} publicações em uso, cada uma com um firmware mínimo (409): "
                                   "publique uma sem --min-firmware quando as placas estiverem atualizadas; nada mudou na nuvem")
    if status == 409 and err == "security_version_rollback":
        floor = v.get("min")
        floor = f" ({floor})" if isinstance(floor, int) else ""
        raise Fail(BUNDLE_REFUSED, f"versão de segurança abaixo da do produto{floor} (409): uma interface antiga não "
                                   "volta; publique com --security-version igual ou maior; nada mudou na nuvem")
    if status == 451:
        raise Fail(BLOCKED, "este bundle está bloqueado pela administração (451) e não pode ser publicado")
    if status == 429:
        most = v.get("max")
        most = f" ({most} por dia por conta)" if isinstance(most, int) else ""
        raise Fail(DAILY_LIMIT, f"as publicações do dia da conta acabaram{most} (429){wait_text(wait)}")
    if status == 503:
        raise Fail(UNAVAILABLE, f"a nuvem está indisponível agora (503{', ' + err if isinstance(err, str) else ''})"
                                f"{wait_text(wait)}")
    if status == 403:
        raise Fail(UNEXPECTED, "recusado antes da API (403; a borda devolve 403/1010 a um cliente que não reconhece): "
                               "confira o --api e se um proxy troca o User-Agent")
    if status == 404:
        raise Fail(UNEXPECTED, "rota não encontrada (404): o --api aponta para um servidor sem a publicação pela CLI")
    if 300 <= status < 400:
        raise Fail(UNEXPECTED, f"a API respondeu um redirecionamento ({status}), que a CLI não segue com a chave; "
                               "confira o --api")
    raise Fail(UNEXPECTED, f"resposta inesperada da nuvem: {status}"
                           f"{' ' + err if isinstance(err, str) else ''}{wait_text(wait)}")


def request(url, method, headers, data, timeout, limit=64 * 1024):
    """(status, headers, at most `limit` bytes of the body, 64 KiB by default) of one request, with no redirect
    followed; Fail(NETWORK) with no answer. Neither the headers sent (the tokens) nor the URL's query go into the
    message."""
    req = urllib.request.Request(url, data=data, method=method, headers={**headers, "User-Agent": USER_AGENT})
    opener = urllib.request.build_opener(NoRedirect)
    try:
        with opener.open(req, timeout=timeout) as r:
            return r.status, r.headers, r.read(limit)
    except urllib.error.HTTPError as e:
        try:
            raw = e.read(limit)
        except OSError:
            raw = b""
        return e.code, e.headers, raw
    except (OSError, http.client.HTTPException) as e:  # URLError, TLS, time out, connection reset
        why = getattr(e, "reason", None) or e
        raise Fail(NETWORK, f"sem resposta de {urllib.parse.urlsplit(url).netloc}: {why}")


def read_oidc_token(token_file):
    """The OIDC token given (--oidc-token-file, `-` the standard input, or DEVUI_OIDC_TOKEN), or None. A text that is
    not a JWT is Fail(NO_KEY); the token never goes into a message."""
    if token_file is not None:
        where = "a entrada padrão" if token_file == "-" else token_file
        try:
            if token_file == "-":
                text = sys.stdin.read(MAX_OIDC_TOKEN + 1)
            else:
                with open(token_file, encoding="utf-8") as f:
                    text = f.read(MAX_OIDC_TOKEN + 1)
        except (OSError, UnicodeDecodeError) as e:
            raise Fail(NO_KEY, f"não consegui ler o token OIDC de {where}: {e.__class__.__name__}")
    else:
        where = f"a variável {OIDC_TOKEN_ENV}"
        text = os.environ.get(OIDC_TOKEN_ENV)
        if text is None or not text.strip():
            return None
    return check_oidc_token(text, where)


def check_oidc_token(text, where):
    token = text.strip()
    if len(token) > MAX_OIDC_TOKEN or not OIDC_FORMAT.fullmatch(token):
        raise Fail(NO_KEY, f"{where} não traz um token OIDC (um JWT: três partes em base64url separadas por ponto, "
                           "sozinho); nada foi enviado à nuvem")
    return token


def github_actions():
    """(URL, token) of the GitHub Actions' request of the OIDC token, or None out of it (or without the job's
    `permissions: id-token: write`, which is what gives these variables)."""
    url, token = os.environ.get(GITHUB_URL_ENV), os.environ.get(GITHUB_TOKEN_ENV)
    if url and url.strip() and token and token.strip():
        return url.strip(), token.strip()
    return None


def audience(a):
    """The audience the token is asked with: --oidc-audience, DEVUI_OIDC_AUDIENCE or the server's default."""
    aud = a.oidc_audience if a.oidc_audience is not None else os.environ.get(OIDC_AUDIENCE_ENV)
    aud = (aud or "").strip() or DEFAULT_AUDIENCE
    if any(c.isspace() for c in aud) or len(aud) > 512:
        raise Fail(USAGE, "o --oidc-audience (ou DEVUI_OIDC_AUDIENCE) é uma URL ou um texto sem espaços")
    return aud


def github_oidc_token(gh, aud, timeout):
    """The GitHub Actions' OIDC token for this audience: GET <ACTIONS_ID_TOKEN_REQUEST_URL>&audience=<aud> with
    `Authorization: bearer <ACTIONS_ID_TOKEN_REQUEST_TOKEN>`, answering {"value": "<JWT>"}."""
    base, token = gh
    u = urllib.parse.urlsplit(base)
    if u.scheme not in ("https", "http") or not u.hostname or (u.scheme == "http" and not is_loopback(u.hostname)):
        raise Fail(NO_KEY, f"a variável {GITHUB_URL_ENV} não é uma URL https://; nada foi enviado")
    if u.fragment:
        raise Fail(NO_KEY, f"a variável {GITHUB_URL_ENV} traz um fragmento (#); nada foi enviado")
    sep = "&" if u.query else ("" if base.endswith("?") else "?")
    url = base + sep + "audience=" + urllib.parse.quote(aud, safe="")
    status, _, raw = request(url, "GET", {"Authorization": f"bearer {token}", "Accept": "application/json"}, None,
                             timeout)
    if status != 200:
        raise Fail(NO_KEY, f"o GitHub Actions não deu o token OIDC ({status}): confira o `permissions: id-token: "
                           "write` do job; nada foi enviado à nuvem")
    value = body_json(raw).get("value")
    if not isinstance(value, str):
        raise Fail(NO_KEY, "o GitHub Actions respondeu sem o token OIDC (o campo value); nada foi enviado à nuvem")
    return check_oidc_token(value, "a resposta do GitHub Actions")


def exchange(a, oidc_token):
    """The credential of 15 minutes the cloud gives for the OIDC token (thingface-server-cs Publicacao/Exchange.cs)."""
    url = api_url(a.api, a.project_key, "oidc")
    status, headers, raw = request(url, "POST", {"Authorization": f"Bearer {oidc_token}",
                                                 "Accept": "application/json"}, b"", a.timeout)
    v = body_json(raw)
    if status in (200, 201):
        cred = v.get("credential")
        if not isinstance(cred, str) or not KEY_FORMAT.fullmatch(cred):
            raise Fail(UNEXPECTED, "a nuvem aceitou o token OIDC, mas não respondeu uma credencial de publicação; "
                                   "nada foi publicado")
        if v.get("product") not in (None, a.project_key):
            raise Fail(UNEXPECTED, "a nuvem respondeu uma credencial de outro produto; nada foi publicado")
        return cred
    wait = retry_after(headers)
    if status == 404:
        raise Fail(OIDC_UNAVAILABLE, "a nuvem não aceita token OIDC (404): o OIDC está desligado nesse servidor (na "
                                     "produção, até a nuvem aceitar o emissor) ou o --api aponta para outro servidor; "
                                     f"até lá, publique com uma chave ({KEY_ENV})")
    if status == 401:
        raise Fail(KEY_REFUSED, "token OIDC recusado (401): nenhuma relação de confiança do produto casa com ele. "
                                "Confira na página do produto (Desenvolvedor > o produto > Publicação pelo CI) o "
                                "repositório (dono/repositório), o ramo e o id do repositório, e o evento e o "
                                "workflow, se fixados; a nuvem também recusa um token já usado ou vencido, de um "
                                "emissor que ela não aceita, com outro público (--oidc-audience), um project_key "
                                "errado ou a conta suspensa; nada foi publicado")
    if status == 429:
        raise Fail(DAILY_LIMIT, f"trocas de token OIDC demais agora (429){wait_text(wait)}; nada foi publicado")
    if status == 503:
        raise Fail(UNAVAILABLE, f"a nuvem está indisponível agora (503){wait_text(wait)}; nada foi publicado")
    if status == 403:
        raise Fail(UNEXPECTED, "recusado antes da API (403; a borda devolve 403/1010 a um cliente que não reconhece): "
                               "confira o --api e se um proxy troca o User-Agent")
    if 300 <= status < 400:
        raise Fail(UNEXPECTED, f"a API respondeu um redirecionamento ({status}) à troca do token OIDC, que a CLI não "
                               "segue; confira o --api")
    err = v.get("error")
    raise Fail(UNEXPECTED, f"resposta inesperada da nuvem à troca do token OIDC: {status}"
                           f"{' ' + err if isinstance(err, str) else ''}{wait_text(wait)}")


def credential_source(a):
    """(key, OIDC token, GitHub Actions' request, audience), read with no network: the key when there is one, else the
    OIDC token given, else the GitHub Actions'; Fail(NO_KEY) with none."""
    if a.oidc_token_file is not None and a.key_file is not None:
        raise Fail(USAGE, "--key-file e --oidc-token-file juntos: use um ou outro")
    key = read_key(a.key_file, required=False)
    if key is not None:
        return key, None, None, None
    token = read_oidc_token(a.oidc_token_file)
    gh = github_actions() if token is None else None
    if token is None and gh is None:
        raise Fail(NO_KEY, f"sem a chave de publicação: ponha-a na variável de ambiente {KEY_ENV} ou num arquivo "
                           "indicado por --key-file (nunca na linha de comando); a chave é criada no portal, em "
                           "Desenvolvedor > o produto > Chaves de publicação. Num CI, o token OIDC dele faz as vezes "
                           f"da chave ({OIDC_TOKEN_ENV}, --oidc-token-file, ou o GitHub Actions com `permissions: "
                           "id-token: write`)")
    return None, token, gh, audience(a)


def read_sign_key(path):
    """The seed of the signing key in --sign-key or DEVUI_SIGN_KEY_FILE, or None without either; Fail(NO_KEY) when
    it is not read (nothing goes in the message but the file's name)."""
    if path is None:
        path = os.environ.get(SIGN_KEY_ENV) or None
    if path is None:
        return None
    try:
        with open(path, encoding="ascii") as f:
            text = f.read(4096)
    except (OSError, UnicodeDecodeError) as e:
        raise Fail(NO_KEY, f"não consegui ler a chave de assinatura de {path}: {e.__class__.__name__}")
    try:
        return devui_sign.read_private(text)
    except devui_sign.SignKeyError as e:
        raise Fail(NO_KEY, f"{path}: {e}; nada foi enviado")


def b64url(b):
    return base64.urlsafe_b64encode(b).rstrip(b"=").decode("ascii")


def check_version(version):
    if not re.fullmatch(r"[0-9A-Za-z.+_-]{1,64}", version):
        raise Fail(USAGE, "--version: até 64 caracteres entre letras, dígitos e . + _ -")


def manifest(container, project_key, version, files, security_version, acoes, min_firmware=None):
    """The packer's canonical manifest; what it refuses (the 8 KB of C5 with the actions) is exit code 2, nothing
    sent."""
    try:
        return devui_pack.manifest(container, project_key, version, files, security_version, acoes,
                                   min_firmware=min_firmware)
    except devui_pack.PackError as e:
        raise Fail(USAGE, f"{e}; nada foi enviado")


def signature_headers(seed, container, project_key, version, files, security_version=None, acoes=None,
                      min_firmware=None):
    """(headers, fingerprint in hex) of a signed publication: the canonical manifest and the 72-byte signature, each in
    base64url without padding (spec §13c.3). The signature is verified here before anything goes."""
    check_version(version)
    man = manifest(container, project_key, version, files, security_version, acoes, min_firmware)
    sig = devui_sign.bundle_signature(seed, container, man)
    public = devui_sign.public_key(seed)
    msg = devui_sign.message(hashlib.sha256(container).digest(), hashlib.sha256(man).digest())
    if not devui_sign.verify(public, msg, sig[8:]):  # a broken arithmetic never reaches the cloud
        raise Fail(UNEXPECTED, "a assinatura feita aqui não confere com a própria chave; nada foi enviado")
    return {"Devui-Manifest": b64url(man), "Devui-Signature": b64url(sig)}, sig[:8].hex()


def load_acoes(a):
    """The named actions of the manifest (B18 etapa 3): --acoes, or acoes.json beside a web folder; None without them.
    A list that breaks a rule is refused here, naming the action and the field, before anything goes."""
    path = a.acoes or (devui_pack.default_acoes(a.source) if os.path.isdir(a.source) else None)
    if path is None:
        return None
    try:
        acoes = devui_pack.read_acoes(path)
    except devui_pack.PackError as e:
        raise Fail(USAGE, f"ações recusadas: {e}; nada foi enviado")
    if acoes:
        print(f"devui publish: {len(acoes)} {'ação' if len(acoes) == 1 else 'ações'} com nome de {path} no manifesto")
    return acoes


def publish(a):
    url = api_url(a.api, a.project_key)
    key, token, gh, aud = credential_source(a)
    seed = read_sign_key(a.sign_key)
    if a.security_version is not None and seed is None:
        raise Fail(USAGE, "--security-version vai no manifesto assinado: use com --sign-key (ou a variável "
                          f"{SIGN_KEY_ENV}); nada foi enviado")
    acoes = load_acoes(a)
    container, files = load_container(a.source, seed is not None)
    extra, signed_by = ({}, None)
    if seed is not None:
        extra, signed_by = signature_headers(seed, container, a.project_key, a.version, files,
                                             a.security_version, acoes, a.min_firmware)
    elif acoes or a.min_firmware:  # the cloud learns the actions and the firmware from the manifest; unsigned, alone
        check_version(a.version)
        extra = {"Devui-Manifest": b64url(manifest(container, a.project_key, a.version, files, None,
                                                              acoes, a.min_firmware))}
    if key is None:  # the token is spent in the exchange: only after the folder packed
        if token is None:
            token = github_oidc_token(gh, aud, a.timeout)
        key = exchange(a, token)
        print("devui publish: token OIDC trocado por uma credencial de 15 min deste produto")
    status, headers, raw = request(url, "POST", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/octet-stream",
        "Accept": "application/json",
        **extra,
    }, container, a.timeout)
    names = [x["nome"] for x in acoes] if acoes else None
    print(f"devui publish: {answer(status, headers, raw, container, signed_by, names)}")
    if a.min_firmware:
        v = body_json(raw)
        if v.get("min_firmware") != a.min_firmware:
            # a cloud of before the requirement publishes it to every board: said, not hidden
            raise Fail(UNEXPECTED, "a nuvem publicou para todas as placas, sem guardar o firmware mínimo (a resposta não "
                                   "traz min_firmware): ela ainda não conhece a exigência; confira no portal")
        older = v.get("older") or []
        print(f"devui publish: só para as placas no firmware {a.min_firmware} ou mais novo; " +
              (f"as outras seguem com a mais nova que atendem, entre {len(older)} de antes" if older else
               "as outras ficam sem interface (nenhuma publicação de antes serve a elas)"))
    return OK


# The tables of the product (P84, T24.4): GET may bring up to 64 tables of 32 fields, far less than this
MAX_TABLES_ANSWER = 1024 * 1024


def credential(a, cmd, notice_on_stderr=False):
    """The key, or the OIDC's credential of 15 minutes (the token is spent here: call it after everything local). The
    notice of the exchange goes to the standard error when the standard output carries JSON (`firmware`)."""
    key, token, gh, aud = credential_source(a)
    if key is None:
        if token is None:
            token = github_oidc_token(gh, aud, a.timeout)
        key = exchange(a, token)
        print(f"devui {cmd}: token OIDC trocado por uma credencial de 15 min deste produto",
              file=sys.stderr if notice_on_stderr else sys.stdout)
    return key


def tables_refusal(status, headers, raw, what="tabelas recusadas"):
    """Fail for an answer of the tables' route (or of the unpublishing) that is not a success (the same codes as
    `publish`)."""
    v = body_json(raw)
    err = v.get("error")
    err = err if isinstance(err, str) and err else None
    why = v.get("why")
    why = why if isinstance(why, str) and why else None
    wait = retry_after(headers)
    if status == 401:
        raise Fail(KEY_REFUSED, "chave recusada (401): não é deste produto, venceu, foi revogada, está errada ou a "
                                "conta está suspensa; nada mudou na nuvem")
    if status in (409, 413, 422):
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem ({status}{', ' + err if err else ''})"
                                   f"{': ' + why if why else ''}; nada mudou na nuvem")
    if status == 429:
        raise Fail(DAILY_LIMIT, f"pedidos demais agora (429){wait_text(wait)}")
    if status == 503:
        raise Fail(UNAVAILABLE, f"a nuvem está indisponível agora (503{', ' + err if err else ''}){wait_text(wait)}")
    if status == 403:
        raise Fail(UNEXPECTED, "recusado antes da API (403; a borda devolve 403/1010 a um cliente que não reconhece): "
                               "confira o --api e se um proxy troca o User-Agent")
    if status == 404:
        raise Fail(UNEXPECTED, "rota não encontrada (404): o --api aponta para um servidor sem as tabelas do produto")
    if 300 <= status < 400:
        raise Fail(UNEXPECTED, f"a API respondeu um redirecionamento ({status}), que a CLI não segue com a chave; "
                               "confira o --api")
    raise Fail(UNEXPECTED, f"resposta inesperada da nuvem: {status}{' ' + err if err else ''}{wait_text(wait)}")


def tables_push(a):
    """PUT /v1/products/<pk>/tables with the list of the file, checked here first (devui_pack.check_tabelas)."""
    url = api_url(a.api, a.project_key, "tables")
    try:
        tabelas = devui_pack.read_tabelas(a.file)
    except devui_pack.PackError as e:
        raise Fail(USAGE, f"tabelas recusadas aqui: {e}; nada foi enviado")
    body = json.dumps(tabelas, ensure_ascii=True, separators=(",", ":")).encode("ascii")
    key = credential(a, "tables")
    status, headers, raw = request(url, "PUT", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }, body, a.timeout)
    if status not in (200, 201):
        tables_refusal(status, headers, raw)
    version = body_json(raw).get("version")
    if not isinstance(version, int) or isinstance(version, bool):
        raise Fail(UNEXPECTED, "a nuvem aceitou, mas não respondeu a versão das tabelas (o campo version): o --api "
                               "aponta para outro servidor? Confira na aba Banco de dados do produto")
    n = len(tabelas)
    print(f"devui tables: gravadas {n} {'tabela' if n == 1 else 'tabelas'} de {a.file}: versão {version} das tabelas "
          "do produto")
    return OK


def tables_get(a):
    """GET /v1/products/<pk>/tables: the product's tables in force, as JSON on the standard output."""
    url = api_url(a.api, a.project_key, "tables")
    key = credential(a, "tables")
    status, headers, raw = request(url, "GET", {"Authorization": f"Bearer {key}", "Accept": "application/json"},
                                   None, a.timeout, MAX_TABLES_ANSWER)
    if status != 200:
        tables_refusal(status, headers, raw)
    try:
        v = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, ValueError):
        v = None
    tabelas, version = (v.get("tables"), v.get("version")) if isinstance(v, dict) else (v, None)
    if not isinstance(tabelas, list):
        raise Fail(UNEXPECTED, "a nuvem respondeu sem a lista das tabelas (o campo tables): o --api aponta para outro "
                               "servidor?")
    print(json.dumps(tabelas, ensure_ascii=True, indent=2))
    n = len(tabelas)
    say(f"{n} {'tabela' if n == 1 else 'tabelas'}" + (f", versão {version}" if isinstance(version, int) else ""),
        "tables")
    return OK


# The destinations of the requests through the cloud (devui.1 spec §13o.5; the hub's proposal 2026-12-19, D2): the list
# lives in the product, never in the firmware; the cloud checks it (the same rule as the console's and the Borda's).
MAX_FETCH_FILE = 16 * 1024


def fetch_push(a):
    """PUT /v1/products/<pk>/fetch with the list of the file (checked by the cloud: 422 invalid_fetch with the field)."""
    url = api_url(a.api, a.project_key, "fetch")
    try:
        with open(a.file, "rb") as f:
            raw = f.read(MAX_FETCH_FILE + 1)
    except OSError as e:
        raise Fail(USAGE, f"não li {a.file}: {e}; nada foi enviado")
    if len(raw) > MAX_FETCH_FILE:
        raise Fail(USAGE, f"{a.file} passa de {MAX_FETCH_FILE} bytes; nada foi enviado")
    try:
        lista = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, ValueError) as e:
        raise Fail(USAGE, f"{a.file} não é JSON: {e}; nada foi enviado")
    if not isinstance(lista, list):
        raise Fail(USAGE, f"{a.file}: esperava uma lista de destinos ([{{host, methods, ...}}]); nada foi enviado")
    body = json.dumps(lista, ensure_ascii=True, separators=(",", ":")).encode("ascii")
    key = credential(a, "fetch")
    status, headers, raw = request(url, "PUT", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }, body, a.timeout)
    if status not in (200, 201):
        tables_refusal(status, headers, raw, "destinos recusados")
    version = body_json(raw).get("version")
    if not isinstance(version, int) or isinstance(version, bool):
        raise Fail(UNEXPECTED, "a nuvem aceitou, mas não respondeu a versão da lista (o campo version): o --api aponta "
                               "para outro servidor? Confira na aba Acesso à internet pela nuvem do produto")
    n = len(lista)
    print(f"devui fetch: gravados {n} {'destino' if n == 1 else 'destinos'} de {a.file}: versão {version} da lista do "
          "produto")
    return OK


def fetch_get(a):
    """GET /v1/products/<pk>/fetch: the product's list in force, as JSON on the standard output."""
    url = api_url(a.api, a.project_key, "fetch")
    key = credential(a, "fetch")
    status, headers, raw = request(url, "GET", {"Authorization": f"Bearer {key}", "Accept": "application/json"},
                                   None, a.timeout, MAX_TABLES_ANSWER)
    if status != 200:
        tables_refusal(status, headers, raw, "destinos recusados")
    v = body_json(raw)
    lista, version = v.get("fetch"), v.get("version")
    if not isinstance(lista, list):
        raise Fail(UNEXPECTED, "a nuvem respondeu sem a lista (o campo fetch): o --api aponta para outro servidor?")
    print(json.dumps(lista, ensure_ascii=True, indent=2))
    n = len(lista)
    say(f"{n} {'destino' if n == 1 else 'destinos'}" + (f", versão {version}" if isinstance(version, int) else ""),
        "fetch")
    return OK


# The phone's resources the product declares (the hub's docs/protocol/recursos-1.md §1): they live in the product, never in
# the bundle nor in the firmware; the cloud checks them (the same rule as the console's). The route takes 32 KiB; the file
# may be bigger, with its spaces.
MAX_PHONE_FILE = 64 * 1024


def phone_count(phone, kinds):
    """What a declaration has, for the message: "2 recursos do celular e 1 frase"."""
    n, k = len(phone), len(kinds)
    return (f"{n} {'recurso' if n == 1 else 'recursos'} do celular"
            + (f" e {k} {'frase' if k == 1 else 'frases'}" if k else ""))


def phone_who(a):
    """Who declares, for the messages: ("um produto", "do produto") and the two of an application (recursos-1 §6.7)."""
    if a.app_product is not None:
        return "um Produto de Aplicação", "do Produto de Aplicação"
    return ("uma aplicação", "da aplicação") if a.app is not None else ("um produto", "do produto")


def phone_url(a):
    for option, value, route in (("--app-product", a.app_product, "app-products"), ("--app", a.app, "apps")):
        if value is None:
            continue
        if not APP_PRODUCT_ID.fullmatch(value):
            raise Fail(USAGE, f"{option} é o código {phone_who(a)[1]} (26 letras e dígitos, no portal)")
        if a.oidc_token_file is not None or a.oidc_audience is not None:
            raise Fail(USAGE, f"{option} não aceita token OIDC: use a chave de publicação {phone_who(a)[1]}")
        return f"{api_base(a.api)}/v1/{route}/{value}/phone"
    return api_url(a.api, a.project_key, "phone")


def phone_key(a):
    """The product's key or the OIDC's credential; an application has only its key."""
    if a.project_key is not None:
        return credential(a, "phone")
    return read_key(a.key_file, place=f"na aba Chaves {phone_who(a)[1]}")


def phone_refusal(a, status, headers, raw):
    """Fail for an answer of the phone's route that is not a success: what an application's has of its own, and the rest
    as the tables' (the same codes)."""
    v = body_json(raw)
    err = v.get("error")
    one, whose = phone_who(a)
    product = a.project_key is not None
    what = "recursos do celular recusados"
    if status == 409 and err == "developer_terms_required":
        # the acceptance is a person's, in the console: a key cannot give it
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem (409, developer_terms_required): o primeiro "
                                   f"recurso de {one} pede o aceite dos termos de desenvolvedor (versão "
                                   f"{v.get('version')} ou mais nova). Quem criou esta chave"
                                   f"{', ou a confiança da CI,' if product else ''} aceita no console, na aba Recursos do "
                                   f"celular {whose}, em Ler e aceitar; depois, repita o comando. Nada mudou na nuvem")
    if not product and status == 409 and err == "conflict":
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem (409, conflict): a declaração {whose} mudou, e a que vale agora é a "
                                   f"versão {v.get('version')}. Veja-a com phone get, acerte o arquivo e o \"version\" dele, "
                                   "se houver, e repita o comando. Nada mudou na nuvem")
    if not product and status == 409 and err == "app_from_product":
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem (409, app_from_product): esta aplicação vem de um Produto de Aplicação, "
                                   "e é ele que declara; use --app-product com o código e a chave dele. Nada mudou na nuvem")
    if not product and status == 401:
        hint = "" if a.app is None else ". A aplicação que vem de um Produto de Aplicação não tem chave: use --app-product"
        raise Fail(KEY_REFUSED, f"chave recusada (401): não é {whose} com este código, venceu, foi revogada, está errada ou a "
                                f"conta está suspensa; nada mudou na nuvem{hint}")
    if not product and status == 404:
        raise Fail(UNEXPECTED, "rota não encontrada (404): o --api aponta para um servidor sem os recursos do celular das "
                               "aplicações")
    tables_refusal(status, headers, raw, what)


def phone_push(a):
    """PUT /v1/products/<pk>/phone (or an application's route, phone_url) with the declaration of the file, whole in place
    of the one in force (checked by the cloud: 422 invalid_phone with the field; with a `version` in the file, 409 conflict
    when it is no longer the one)."""
    url = phone_url(a)
    try:
        with open(a.file, "rb") as f:
            raw = f.read(MAX_PHONE_FILE + 1)
    except OSError as e:
        raise Fail(USAGE, f"não li {a.file}: {e}; nada foi enviado")
    if len(raw) > MAX_PHONE_FILE:
        raise Fail(USAGE, f"{a.file} passa de {MAX_PHONE_FILE} bytes; nada foi enviado")
    try:
        decl = json.loads(raw.decode("utf-8"))
        # in UTF-8, not in \u escapes: six resources and 32 phrases in full fit the route's 32 KiB only so
        body = json.dumps(decl, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    except ValueError as e:  # not UTF-8, not JSON, or half of a surrogate pair in a text
        raise Fail(USAGE, f"{a.file} não é JSON: {e}; nada foi enviado")
    # without `phone` the cloud refuses too: an empty object would take every resource out by mistake
    if not isinstance(decl, dict) or not isinstance(decl.get("phone"), dict) \
            or not isinstance(decl.get("kinds", {}), dict):
        form = '{"phone": {"notice": {"pt", "en"}, ...}, "kinds"?: {...}}' if a.project_key is not None \
            else '{"phone": {"alarm": {"pt", "en"}, ...}}'
        raise Fail(USAGE, f"{a.file}: esperava {form}; nada foi enviado")
    key = phone_key(a)
    status, headers, raw = request(url, "PUT", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }, body, a.timeout)
    if status not in (200, 201):
        phone_refusal(a, status, headers, raw)
    version = body_json(raw).get("version")
    if not isinstance(version, int) or isinstance(version, bool):
        raise Fail(UNEXPECTED, "a nuvem aceitou, mas não respondeu a versão da declaração (o campo version): o --api "
                               f"aponta para outro servidor? Confira na aba Recursos do celular {phone_who(a)[1]}")
    print(f"devui phone: {a.file} gravado, com {phone_count(decl['phone'], decl.get('kinds', {}))}: versão {version} "
          f"da declaração {phone_who(a)[1]}")
    return OK


def phone_get(a):
    """GET /v1/products/<pk>/phone (or an application's route, phone_url): the declaration in force, as JSON on the
    standard output, ready for a push."""
    url = phone_url(a)
    key = phone_key(a)
    status, headers, raw = request(url, "GET", {"Authorization": f"Bearer {key}", "Accept": "application/json"},
                                   None, a.timeout, MAX_TABLES_ANSWER)
    if status != 200:
        phone_refusal(a, status, headers, raw)
    v = body_json(raw)
    phone, kinds, version = v.get("phone"), v.get("kinds", {}), v.get("version")
    if not isinstance(phone, dict) or not isinstance(kinds, dict):
        raise Fail(UNEXPECTED, "a nuvem respondeu sem a declaração (o campo phone): o --api aponta para outro servidor?")
    print(json.dumps({"phone": phone, **({"kinds": kinds} if a.project_key is not None else {})}, ensure_ascii=True,
                     indent=2))
    say(phone_count(phone, kinds) + (f", versão {version}" if isinstance(version, int) else ""), "phone")
    return OK


def refused_text(*sources):
    return ("esquema" if any(isinstance(x, dict) and x.get("format") == 2 for x in sources) else "contrato") + " recusado"


def read_contract(path):
    """(the contract normalized, the file's bytes); Fail(USAGE) naming the file, the field, the reason and the code."""
    src = None
    try:
        with open(path, "rb") as f:
            raw = f.read(devui_contract.MAX_FILE + 1)
    except OSError as e:
        raise Fail(USAGE, f"não li {path}: {e.strerror or e}")
    try:
        src = devui_contract.parse(raw)
        return devui_contract.normalize_any(src), raw
    except devui_contract.ContractError as e:
        raise Fail(USAGE, f"{refused_text(src)}: {path}: {e}")


# The published versions of a schema (`format` 2): frozen copies beside the file the person edits
COPIES = "esquema"


def copy_name(c):
    return f"{c['name']}.v{c['version']}.json"


def is_copy(path, c):
    """The file is itself one of the copies, as when a CI pushes them to another product."""
    return (os.path.basename(path), os.path.basename(os.path.dirname(os.path.abspath(path)))) == (copy_name(c), COPIES)


def how_to_get(name, version, copy):
    """The command that brings a published version back, whole: a redirection of the shell may write it in UTF-16."""
    return f"devui schema get --name {name} --version {version} --project-key pk_... --out {quoted(copy)}"


def copies_folder(path, c):
    return os.path.dirname(path) if is_copy(path, c) else os.path.join(os.path.dirname(path), COPIES)


def published(path, c):
    """{version: (contract, bytes, path)} of the copies of this schema beside the file; none of a `format` 1."""
    folder, out = copies_folder(path, c), {}
    try:
        names = sorted(os.listdir(folder or ".")) if c["format"] == 2 else []
    except OSError:  # no folder: nothing published yet
        names = []
    for n in names:
        m = re.fullmatch(re.escape(c["name"]) + r"\.v([1-9][0-9]{0,4})\.json", n)
        if m:
            where = os.path.join(folder, n)
            copy, raw = read_contract(where)
            if copy_name(copy) != n:
                raise Fail(USAGE, f"{where} traz {contract_name_text(copy)}: a cópia de uma versão publicada não se edita nem "
                                  f"muda de nome; traga de volta a original, do git ou com {how_to_get(c['name'], m[1], where)}")
            out[copy["version"]] = (copy, raw, where)
    return out


def quoted(path):
    """A path inside a command to copy: with /, which every shell of the Windows takes, and Git Bash takes nothing else."""
    path = path.replace(os.sep, "/")
    return f'"{path}"' if " " in path else path


def every_version(paths, done):
    """[(contract, bytes, path)] of every version, sorted: the files given and, of a schema, the copies of what was published;
    and the numbers of these. Fail(USAGE) when they do not agree, or a file changed what was published."""
    given = [(*read_contract(p), p) for p in paths]
    copies = {}
    for c, _, path in given:
        copies.update(published(path, c))
    for c, raw, path in given:
        v = c["version"]
        if v not in copies or copies[v][0]["name"] != c["name"]:
            continue
        what = None
        if devui_contract.digest(copies[v][0]) != devui_contract.digest(c):
            what = f"{path} mudou"
        else:  # the cloud takes neither one of these, which the hash does not have (contrato-2.md §6)
            old, new = (devui_contract.notes(devui_contract.parse(x)) for x in (copies[v][1], raw))
            where = next((at for (at, a), (_, b) in zip(old, new) if a != b), None)
            if where:
                what = f"em {path} mudou {where}"
        if what:
            raise Fail(USAGE, f"{what}, mas a versão {v} já foi publicada: rode devui schema next {quoted(path)} para "
                              f"criar a versão {max(copies) + 1} com o que você mudou; nada foi {done}")
    numbers = {c["version"] for c, _, _ in given}
    versions = given + [x for v, x in copies.items() if v not in numbers]
    try:
        devui_contract.check_versions([c for c, _, _ in versions])
    except devui_contract.ContractError as e:
        raise Fail(USAGE, f"{refused_text(*[c for c, _, _ in versions])}: {e}")
    return sorted(versions, key=lambda x: x[0]["version"]), sorted(copies)


def contract_name_text(c):
    return f"{c['name']} versão {c['version']}"


def contract_check(a):
    versions, copies = every_version(a.files, "gravado")
    for c in (c for c, _, path in versions if path in a.files):
        print(f"devui {a.cmd}: {contract_name_text(c)}: válido, hash {devui_contract.digest(c)}")
        for line in devui_contract.account(c, pt=True) + (devui_contract.messages_account(c) if c["format"] == 2 else []):
            print(f"  {line}")
    if copies:
        print(f"devui {a.cmd}: já publicadas, com a cópia em {COPIES}/: {', '.join(str(v) for v in copies)}")
    return OK


def contract_gen(a):
    """The generated files. Everything is checked and made before the first one is written."""
    if a.c is None and a.js is None and a.ts is None and a.rust is None:
        raise Fail(USAGE, "diga o que gerar: --c ARQUIVO.h, --js ARQUIVO.js ou os dois; de um esquema (formato 2), "
                          "também --ts ARQUIVO.d.ts e --rust ARQUIVO.rs")
    if a.ts is not None and not a.ts.endswith(".d.ts"):
        raise Fail(USAGE, f"o arquivo dos tipos termina em .d.ts, ao lado do --js e com o mesmo nome; veio {a.ts}; nada foi gravado")
    versions = every_version(a.files, "gravado")[0]
    contracts = [c for c, _, _ in versions]
    newest = contracts[-1]
    schema = any(c["format"] == 2 for c in contracts)
    if not schema and a.ts is not None:
        raise Fail(USAGE, "--ts é só do esquema (formato 2), e o contrato é do formato 1: gere --c e --js; nada foi gravado")
    if a.rust is not None and newest["format"] != 2:
        raise Fail(USAGE, f"--rust é só do esquema (formato 2), e {contract_name_text(newest)} é do formato 1; nada foi gravado")
    texts, sources = [], [(devui_contract.parse(raw), c) for c, raw, _ in versions]
    try:
        if a.c is not None:
            texts.append((a.c, devui_contract.schema_header(*sources[-1]) if newest["format"] == 2 else devui_contract.c_header(newest)))
        if a.rust is not None:
            texts.append((a.rust, devui_contract_rust.rust_module(*sources[-1])))
    except devui_contract.ContractError as e:
        raise Fail(USAGE, f"{refused_text(newest)}: {e}; nada foi gravado")
    if a.js is not None:
        texts.append((a.js, devui_contract.schema_module(sources) if schema else devui_contract.js_module(contracts)))
    if a.ts is not None:
        texts.append((a.ts, devui_contract.schema_types(sources)))
    if a.check:
        stale = []
        for path, text in texts:
            try:
                with open(path, encoding="utf-8") as f:  # git may have made the ends of line CRLF: not a difference
                    same = f.read() == text
            except (OSError, UnicodeDecodeError):
                same = False
            if not same:
                stale.append(path)
        if stale:
            raise Fail(UNEXPECTED, f"desatualizado: {', '.join(stale)}; rode devui {a.cmd} gen sem --check")
        print(f"devui {a.cmd}: em dia: {', '.join(p for p, _ in texts)}")
        return OK
    for path, text in texts:
        try:
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        except OSError as e:
            raise Fail(USAGE, f"não gravei {path}: {e.strerror or e}")
        print(f"devui {a.cmd}: {path} gerado de " + ", ".join(
            contract_name_text(c) for c in ([newest] if path in (a.c, a.rust) else contracts)))
        if path == a.c and newest["format"] == 2:
            for line in devui_contract.board_account(newest):
                print(f"  {line}")
    return OK


def contract_next(a):
    """The next number in the schema's file, for what was published to stay as it is."""
    c, raw = read_contract(a.file)
    if c["format"] == 1:
        raise Fail(USAGE, "next é do esquema (formato 2). No formato 1 cada versão tem o seu arquivo: copie este com outro nome "
                          'e suba o "version" na cópia; nada foi gravado')
    if is_copy(a.file, c):
        raise Fail(USAGE, f"{a.file} é a cópia de uma versão publicada, que não muda: rode next no arquivo que você edita, "
                          f"ao lado da pasta {COPIES}/; nada foi gravado")
    copies = published(a.file, c)
    version = max([c["version"], *copies]) + 1
    if version > 65535:
        raise Fail(USAGE, "a versão 65535 é a última; nada foi gravado")
    try:
        text = devui_contract.next_version(raw, version)
    except devui_contract.ContractError as e:
        raise Fail(USAGE, f"{a.file}: {e}; nada foi gravado")
    try:
        with open(a.file, "wb") as f:
            f.write(text)
    except OSError as e:
        raise Fail(USAGE, f"não gravei {a.file}: {e.strerror or e}")
    print(f"devui {a.cmd}: {a.file} agora é a versão {version}")
    if c["version"] not in copies:
        copy = os.path.join(copies_folder(a.file, c), copy_name(c))
        say(f"aviso: a versão {c['version']} não tem cópia em {copy}. Se ela nunca foi publicada, está tudo certo. Se foi, traga-a "
            f"do produto, para a página continuar falando com as placas que a usam: {how_to_get(c['name'], c['version'], copy)}", a.cmd)
    return OK


def contract_refusal(status, headers, raw, what):
    """Fail for an answer of the contracts' routes that is not a success: the refusals of theirs, then the tables'."""
    v = body_json(raw)
    err, field, code, why = (v.get(k) if isinstance(v.get(k), str) and v.get(k) else None
                             for k in ("error", "field", "code", "why"))
    if status == 409 and err == "contract_version_taken":
        raise Fail(BUNDLE_REFUSED, "essa versão já está registrada com outro conteúdo (409, contract_version_taken): uma "
                                   "versão publicada não muda; suba o \"version\" do contrato; nada mudou na nuvem")
    if status == 422:
        detail = ": ".join(x for x in (field, code, why) if x)
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem (422{', ' + err if err else ''}){': ' + detail if detail else ''}; "
                                   "nada mudou na nuvem")
    if status == 404:
        raise Fail(UNEXPECTED, f"não encontrado (404{', ' + err if err else ''}): o produto não tem esse contrato ou essa "
                               "versão registrada, ou o --api aponta para um servidor sem os contratos")
    tables_refusal(status, headers, raw, what)


def contract_push(a):
    """PUT /v1/products/<pk>/contracts/<name>/<version> with the file as it is, checked here first."""
    api_url(a.api, a.project_key)  # a bad --api or --project-key comes before the file, as in the others
    c, raw = next((c, raw) for c, raw, path in every_version([a.file], "enviado")[0] if path == a.file)
    want = devui_contract.digest(c)
    url = api_url(a.api, a.project_key, f"contracts/{c['name']}/{c['version']}")
    key = credential(a, a.cmd)
    status, headers, answer_raw = request(url, "PUT", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }, raw, a.timeout)
    if status not in (200, 201):
        if c["format"] == 2:
            schema_refusal(a, c, status, body_json(answer_raw))
        contract_refusal(status, headers, answer_raw, refused_text(c))
    got = body_json(answer_raw).get("hash")
    if got != want:
        raise Fail(UNEXPECTED, f"a nuvem aceitou, mas respondeu o hash {str(got)[:64]!r}, não o do contrato ({want}): o "
                               "--api aponta para outro servidor? A placa seria recusada; confira o contrato no produto")
    print(f"devui {a.cmd}: {contract_name_text(c)} " + ("registrada" if status == 201 else "já estava registrada, igual")
          + f": hash {want}")
    if c["format"] == 2:
        freeze(a, c, raw)
    return OK


def schema_refusal(a, c, status, v):
    """Fail for the two refusals of a `push` that a schema has its own way out of; the others are the contract's."""
    # a cloud of before the `format` 2 stops at the first thing it does not know: the format, or one of the two new keys
    if status == 422 and (v.get("code") == "bad_format" or v.get("code") == "unknown_key" and v.get("field") in ("actions", "refuse")):
        raise Fail(BUNDLE_REFUSED, "a nuvem ainda não registra o esquema (formato 2): tente de novo depois que ela for atualizada. O "
                                   "registro só faz falta para o histórico, a API e os webhooks; o estado e as actions entre a "
                                   f"página e a placa não dependem dele. Nada mudou na nuvem, e a versão {c['version']} segue livre "
                                   f"para mudar (422, {v['code']})")
    if status == 409 and v.get("error") == "contract_version_taken":
        copy = os.path.join(copies_folder(a.file, c), copy_name(c))
        if is_copy(a.file, c):
            raise Fail(BUNDLE_REFUSED, f"a versão {c['version']} já foi publicada neste produto com outro conteúdo (409, "
                                       f"contract_version_taken), e {a.file} é a cópia dela, que não se edita: se você a mudou, traga a "
                                       f"original, do git ou com {how_to_get(c['name'], c['version'], copy)}; nada mudou na nuvem")
        bring = "" if os.path.exists(copy) else f"traga a que está lá ({how_to_get(c['name'], c['version'], copy)}) e "
        raise Fail(BUNDLE_REFUSED, f"a versão {c['version']} já foi publicada neste produto com outro conteúdo (409, "
                                   f"contract_version_taken), nem que seja só um unit ou um label: {bring}rode devui schema next {quoted(a.file)}; nada mudou na nuvem")


def freeze(a, c, raw):
    """The copy of what was just published, the file as it is. Over the one that is already there it only changes how the same
    thing is written: every_version let nothing else through."""
    folder = copies_folder(a.file, c)
    copy = os.path.join(folder, copy_name(c))
    try:
        if is_copy(a.file, c):
            return
        os.makedirs(folder, exist_ok=True)
        with open(copy, "wb") as f:
            f.write(raw)
    except OSError as e:
        raise Fail(UNEXPECTED, f"a versão foi publicada, mas não gravei a cópia dela em {copy}: {e.strerror or e}; resolva isso e "
                               "rode o mesmo push de novo, que não publica duas vezes")
    print(f"devui {a.cmd}: cópia em {copy}: guarde-a com o projeto, no git; para mudar o esquema daqui em diante, comece por "
          f"devui schema next {quoted(a.file)}")


def contract_get(a):
    """GET /v1/products/<pk>/contracts, the list, or .../<name>/<version>, its source, as JSON on the standard output, or in
    the file of --out."""
    if (a.name is None) != (a.version is None):
        raise Fail(USAGE, "--name e --version vão juntos; sem os dois, a lista dos contratos do produto")
    if a.out is not None and a.name is None:
        raise Fail(USAGE, "--out grava uma versão: diga qual, com --name e --version")
    url = api_url(a.api, a.project_key, "contracts" + (f"/{a.name}/{a.version}" if a.name else ""))
    key = credential(a, a.cmd, notice_on_stderr=True)
    status, headers, raw = request(url, "GET", {"Authorization": f"Bearer {key}", "Accept": "application/json"},
                                   None, a.timeout, MAX_TABLES_ANSWER)
    if status != 200:
        contract_refusal(status, headers, raw, "pedido recusado")
    try:
        v = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, ValueError):
        v = None
    what = "source" if a.name else "contracts"
    if not isinstance(v, dict) or not isinstance(v.get(what), dict if a.name else list):
        raise Fail(UNEXPECTED, f"a nuvem respondeu sem o campo {what}: o --api aponta para outro servidor?")
    if a.name:
        say(f"{a.name} versão {a.version}: hash {v.get('hash')}", a.cmd)
    v = v[what]
    if a.out is not None:
        try:
            os.makedirs(os.path.dirname(a.out) or ".", exist_ok=True)
            with open(a.out, "w", encoding="utf-8", newline="\n") as f:
                f.write(json.dumps(v, ensure_ascii=False, indent=2) + "\n")
        except OSError as e:
            raise Fail(USAGE, f"não gravei {a.out}: {e.strerror or e}")
        print(f"devui {a.cmd}: {a.name} versão {a.version} gravada em {a.out}")
        return OK
    print(json.dumps(v, ensure_ascii=True, indent=2))
    return OK


# The rates a contract lets change after it is published (contrato-1.md §1.2): fields, destinations and buffer do not
CONTRACT_RATES = {"screen": ("every", "alive", "whole", "idle"),
                  "history": ("every", "keep", "live", "guest", "send", "send.time", "send.samples", "send.bytes")}


def contract_rates(kind, pairs):
    """The object of --screen or --history, in the file's form; each value is checked alone here, and together with
    the contract's by the cloud."""
    out, seen = {}, set()
    for pair in pairs or []:
        k, eq, v = pair.partition("=")
        where = f"--{kind} {k}"
        if not eq or not v or k not in CONTRACT_RATES[kind]:
            raise Fail(USAGE, f"--{kind} {pair!r}: esperava CHAVE=VALOR, com a chave entre "
                              f"{', '.join(CONTRACT_RATES[kind])}; nada foi enviado")
        if k in seen:
            raise Fail(USAGE, f"{where} veio duas vezes; nada foi enviado")
        seen.add(k)
        if k == "live":
            if v not in ("true", "false"):
                raise Fail(USAGE, f"{where}: true ou false; nada foi enviado")
            out[k] = v == "true"
        elif k == "send":
            if "send" in out:
                raise Fail(USAGE, "--history send=now não vai com send.time, send.samples nem send.bytes; nada foi enviado")
            if v != "now":
                raise Fail(USAGE, f"{where}: now, ou então send.time, send.samples e send.bytes; nada foi enviado")
            out[k] = v
        elif k.startswith("send."):
            if "send" in seen:
                raise Fail(USAGE, "--history send=now não vai com send.time, send.samples nem send.bytes; nada foi enviado")
            if k != "send.time":
                if not re.fullmatch(r"[0-9]{1,9}", v):
                    raise Fail(USAGE, f"{where}: esperava um número inteiro; nada foi enviado")
                v = int(v)
            out.setdefault("send", {})[k[5:]] = v
        else:
            out[k] = v
    try:
        devui_contract.check_adjustment(kind, out)
    except devui_contract.ContractError as e:
        raise Fail(USAGE, f"ajuste recusado: {e}; nada foi enviado")
    return out


def contract_set(a):
    """PUT /v1/products/<pk>/contracts/<name>/rates: the adjustment of the product or of one device."""
    url = api_url(a.api, a.project_key, f"contracts/{a.name}/rates")
    screen, history = contract_rates("screen", a.screen), contract_rates("history", a.history)
    if a.defaults == bool(screen or history):
        raise Fail(USAGE, "diga o ajuste (--screen CHAVE=VALOR, --history CHAVE=VALOR), ou --defaults sozinho para voltar "
                          "ao que o contrato diz; nada foi enviado")
    body = json.dumps({"device": a.device, "screen": screen, "history": history}, ensure_ascii=True,
                      separators=(",", ":")).encode("ascii")
    key = credential(a, a.cmd)
    status, headers, raw = request(url, "PUT", {
        "Authorization": f"Bearer {key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }, body, a.timeout)
    if status not in (200, 201, 204):
        contract_refusal(status, headers, raw, "ajuste recusado")
    whose = f"do dispositivo {a.device}" if a.device else "do produto"
    print(f"devui {a.cmd}: {a.name}: " + (f"o ajuste {whose} saiu" if a.defaults else f"ajuste {whose} gravado"))
    return OK


def contract(a):
    return {"check": contract_check, "gen": contract_gen, "push": contract_push, "get": contract_get,
            "set": contract_set, "next": contract_next}[a.action](a)


def unpublish(a):
    """DELETE /v1/products/<pk>/bundle: the product's publication in force leaves every device (P84, decision 10)."""
    url = api_url(a.api, a.project_key)
    key = credential(a, "unpublish")
    status, headers, raw = request(url, "DELETE", {"Authorization": f"Bearer {key}", "Accept": "application/json"},
                                   None, a.timeout)
    if status == 409:
        err = body_json(raw).get("error")
        if err == "no_cli_bundle":
            raise Fail(BUNDLE_REFUSED, "o produto não tem uma publicação em vigor (409 no_cli_bundle): nada a despublicar")
        if err == "product_locked":
            raise Fail(BUNDLE_REFUSED, "o produto está travado (409 product_locked): a publicação assinada em vigor fica; "
                                       "destrave no portal para despublicar")
    if status != 200:
        tables_refusal(status, headers, raw, "despublicação recusada")
    retired = body_json(raw).get("retired")
    back = body_json(raw).get("back_to")
    if not isinstance(retired, str) or not re.fullmatch(r"[0-9a-f]{64}", retired):
        raise Fail(UNEXPECTED, "a nuvem respondeu 200 sem o hash retirado (o campo retired): o --api aponta para outro "
                               "servidor? Confira a publicação na página do produto")
    print(f"devui unpublish: a publicação {retired} saiu de todos os dispositivos do produto" +
          (f"; volta a valer a de antes, {back}" if isinstance(back, str) else ""))
    return OK


# The Produto de Aplicação: thingface-server-cs Aplicacoes/AppProductVersions.cs (AppProductsV1, the routes on the api.
# host). Its id is the portal's, 26 characters of base32
APP_PRODUCT_ID = re.compile(r"[a-z2-7]{26}")
APP_REFUSALS = {
    "version_withdrawn": "essa versão já foi retirada, e não volta",
    "phase_backwards": "a parte liberada só aumenta; para desfazer, retire a versão (app withdraw)",
    "version_limit": "o Produto de Aplicação chegou ao limite de versões: retire as antigas",
}


def app_call(a, key, method, path="", data=None, headers=None):
    """The JSON of one route of the Produto de Aplicação, or the Fail of its refusal."""
    if not APP_PRODUCT_ID.fullmatch(a.app_product):
        raise Fail(USAGE, "--app-product é o código do Produto de Aplicação (26 letras e dígitos, no portal)")
    status, hs, raw = request(f"{api_base(a.api)}/v1/app-products/{a.app_product}/versions{path}", method, {
        "Authorization": f"Bearer {key}", "Accept": "application/json", **(headers or {})}, data, a.timeout,
        limit=1024 * 1024)
    v = body_json(raw)
    if status in (200, 201):
        return v
    err = v.get("error")
    if status == 404 and path:
        raise Fail(BUNDLE_REFUSED, "o Produto de Aplicação não tem essa versão (404); veja com app versions")
    if status == 409 and err in APP_REFUSALS:
        raise Fail(BUNDLE_REFUSED, f"{APP_REFUSALS[err]} (409 {err}); nada mudou na nuvem")
    if status == 401:
        raise Fail(KEY_REFUSED, "chave recusada (401): não é deste Produto de Aplicação, venceu, foi revogada ou está "
                                "errada; nada mudou na nuvem")
    answer(status, hs, raw, b"")  # the refusals an app shares with a publication: it always raises here
    raise Fail(UNEXPECTED, f"resposta inesperada da nuvem: {status}")


def app_requires(pairs):
    out = {}
    for p in pairs or []:
        alias, sep, least = p.partition("=")
        if not sep or not alias or alias in out:
            raise Fail(USAGE, f"--requires é APELIDO=VERSÃO, um por apelido (recebi {p!r})")
        out[alias] = least
    return out


def app_release(a, key, number, percent):
    v = app_call(a, key, "POST", f"/{number}/release", json.dumps({"percent": percent}).encode(),
                 {"Content-Type": "application/json"})
    say(f"versão {number} liberada para {v.get('percent')} % das aplicações", "app")
    return v


def app(a):
    """The versions of a Produto de Aplicação: publish, release, withdraw and versions."""
    if a.action == "publish":
        requires = app_requires(a.requires)
        with contextlib.redirect_stdout(sys.stderr):  # the standard output is the cloud's JSON
            container, files = load_container(a.source)
        key = read_key(a.key_file, place="na aba Chaves do Produto de Aplicação")
        devices = {d["alias"]: d["product"] for d in app_call(a, key, "GET").get("devices") or []}
        for alias in a.use or []:
            if alias not in devices:
                raise Fail(USAGE, f"--use: o Produto de Aplicação não tem o apelido {alias!r} (tem: {', '.join(devices)})")
        devices = {k: p for k, p in devices.items() if not a.use or k in a.use}
        try:
            man = devui_pack.manifest(container, a.app_product, "0.0.0", files, devices=devices, requires=requires)
        except devui_pack.PackError as e:
            raise Fail(USAGE, f"{e}; nada foi enviado")
        v = app_call(a, key, "POST", data=container, headers={
            "Content-Type": "application/octet-stream", "Devui-Manifest": b64url(man)})
        number = v.get("number")
        if v.get("hash") != hashlib.sha256(container).hexdigest() or not isinstance(number, int):
            raise Fail(UNEXPECTED, "a nuvem aceitou, mas não respondeu o hash do contêiner enviado; confira no portal")
        say(f"versão {number} publicada; " + ("liberando" if a.release else
                                              f"não chega a ninguém até você liberar (app release {number})"), "app")
        if a.release:
            v = app_release(a, key, number, 100)
    else:
        key = read_key(a.key_file, place="na aba Chaves do Produto de Aplicação")
        if a.action == "versions":
            v = app_call(a, key, "GET")
        elif a.action == "release":
            v = app_release(a, key, a.number, a.percent)
        else:
            v = app_call(a, key, "POST", f"/{a.number}/withdraw", b"")
            say(f"versão {a.number} retirada: quem a usava volta à mais nova das outras que atende", "app")
    show_json(v)
    return OK


# The firmware (OTA, T38.5; D-OTA20): thingface-server-cs Firmware/FirmwareV1.cs (the routes on the api. host),
# Firmware/Releases.cs (the upload's query) and Firmware/Rollouts.cs (the rollout's body). The chips are the table of
# ThingFace.Formats/FirmwareEnvelope.cs, by the HELLO's name; the ESP8266's image carries no version, so it is required
FIRMWARE_CHIPS = ("esp32", "esp32s2", "esp32c3", "esp32s3", "esp32c2", "esp32c6", "esp32h2", "esp32p4", "esp32c5",
                  "esp8266")
FIRMWARE_MAX = 0x600000  # FirmwareReleases.MaxImage: 6 MB in every product (20/11/2026; whether it fits the slot,
# the board says: the Borda only offers an image that fits the FW_SPACE of its HELLO)
ROLLOUT_LIST_MAX = 1000  # FirmwareRollouts.ListMax
# the phases (T42.1, D-OTA28): FirmwareRolloutRules.Phases and FirmwareRollouts.PhasesOf
FAILURE_PCT_MAX = 100
FAILURE_MIN_MAX = 1000  # Phases.FailureMinMax
PHASE_MINUTES_MAX = 7 * 24 * 60  # Phases.MinutesMax
FIRMWARE_VERSION_MAX = 32  # FirmwareEnvelope.ValidVersion: 1 to 32 bytes of UTF-8, no control character
DEVICE_ID = re.compile(r"[a-z0-9]{1,64}")  # Frota.FleetSort.IsId
ROLLOUT_ID = re.compile(r"[a-z0-9]{1,64}")
FIRMWARE_KEY_ID = re.compile(r"[0-9a-f]{16}")
FIRMWARE_COMMIT = re.compile(r"[0-9A-Za-z._/-]{1,64}")
# the release notes (D-OTA34): Comum/Firmware/FirmwareReleaseNotes.cs (MaxChars, MaxBytes), code points as len() counts
FIRMWARE_NOTES_MAX = 2000
FIRMWARE_NOTES_MAX_BYTES = 4000
# An answer of the rollout's state: up to 500 boards a page
MAX_FIRMWARE_ANSWER = 4 * 1024 * 1024
MAX_ROLLOUT_PAGES = 10000


def firmware_url(a, *path, query=None):
    url = api_url(a.api, a.project_key, "firmware/" + "/".join(path))
    return url + ("?" + urllib.parse.urlencode(query) if query else "")


def firmware_version(text):
    """argparse type of --version of the firmware: 1 to 32 bytes of UTF-8, no control character."""
    n = len(text.encode("utf-8"))
    if not 1 <= n <= FIRMWARE_VERSION_MAX or any(ord(c) < 0x20 or 0x7F <= ord(c) < 0xA0 for c in text):
        raise argparse.ArgumentTypeError(f"de 1 a {FIRMWARE_VERSION_MAX} bytes, sem caractere de controle")
    return text


ATTACH_NAME = re.compile(r"[a-z][a-z0-9_]{0,11}")


def attach_spec(text):
    """argparse type of --attach: NAME:VERSION:FILE (the release's attachment, 22/11: the name of 1 to 12 of
    [a-z0-9_] starting with a letter, the version of 1 to 32 bytes; the file the rest, a Windows path with its drive
    included)."""
    parts = text.split(":", 2)
    if len(parts) != 3 or not ATTACH_NAME.fullmatch(parts[0]) or not parts[2]:
        raise argparse.ArgumentTypeError("NOME:VERSÃO:ARQUIVO, o nome de 1 a 12 de [a-z0-9_] começando por letra "
                                         "(c6:1.2.0:build/c6.bin)")
    return parts[0], firmware_version(parts[1]), parts[2]


FLASH_KINDS = {"bootloader": 1, "table": 2, "otadata": 3, "app": 4}
FLASH_PART_MAX = 128 * 1024  # FlashPacks.PartMax: each part that is not the app
FLASH_TABLE_MAX = 0xC00
FLASH_SECTOR = 0x1000


def flash_part_spec(text):
    """argparse type of --part: KIND:OFFSET[:FILE] (the flash pack, firmware-1.md §11 of the hub): the kind one of
    bootloader, table, otadata or app, the offset in hex or decimal (a multiple of 4 KB), the file for all but the app
    (the app's bytes are the release's). A Windows path keeps its drive (the file is the rest)."""
    parts = text.split(":", 2)
    bad = argparse.ArgumentTypeError("TIPO:OFFSET[:ARQUIVO], o tipo bootloader, table, otadata ou app, o offset "
                                     "múltiplo de 4 KB (table:0x8000:build/partition-table.bin, app:0x10000)")
    if len(parts) < 2 or parts[0] not in FLASH_KINDS:
        raise bad
    try:
        off = int(parts[1], 0)
    except ValueError:
        raise bad
    path = parts[2] if len(parts) == 3 and parts[2] else None
    if off < 0 or off > 0xFFFFFFFF or off % FLASH_SECTOR or (parts[0] == "app") != (path is None):
        raise bad
    return parts[0], off, path


def flash_parts_of_build(d):
    """The parts of the flash pack from an ESP-IDF build folder: its flasher_args.json (bootloader, partition-table,
    otadata and app, each with the offset and the file), and the chip of the build. A build with flash encryption (an
    entry with "encrypted" true) is refused: the portal writes in clear text."""
    path = os.path.join(d, "flasher_args.json")
    try:
        with open(path, encoding="utf-8") as f:
            args = json.load(f)
    except (OSError, ValueError) as e:
        raise Fail(USAGE, f"não consegui ler {path} ({e}): passe a pasta do build do ESP-IDF, ou as partes com --part; "
                          "nada foi enviado")
    if not isinstance(args, dict):
        raise Fail(USAGE, f"{path} não é o flasher_args.json do ESP-IDF; nada foi enviado")
    out = []
    for key, kind in (("bootloader", "bootloader"), ("partition-table", "table"), ("otadata", "otadata"), ("app", "app")):
        entry = args.get(key)
        if not isinstance(entry, dict):
            if kind == "otadata":
                continue
            raise Fail(USAGE, f"{path} sem a parte {key}; nada foi enviado")
        if str(entry.get("encrypted", "false")).lower() == "true":
            raise Fail(USAGE, f"o build de {d} usa a criptografia da flash: o portal grava em claro e não grava essa "
                              "placa; nada foi enviado")
        try:
            off = int(str(entry.get("offset")), 0)
        except ValueError:
            raise Fail(USAGE, f"{path}: o offset de {key} não é um número; nada foi enviado")
        if off < 0 or off > 0xFFFFFFFF or off % FLASH_SECTOR:
            raise Fail(USAGE, f"{path}: o offset de {key} (0x{off:x}) não é múltiplo de 4 KB; nada foi enviado")
        file = entry.get("file")
        if kind != "app" and not isinstance(file, str):
            raise Fail(USAGE, f"{path}: a parte {key} sem o arquivo; nada foi enviado")
        out.append((kind, off, None if kind == "app" else os.path.join(d, file)))
    chip = (args.get("extra_esptool_args") or {}).get("chip")
    return out, chip if isinstance(chip, str) else None


def flash_table(table):
    """The entries (type, subtype, offset) of an ESP-IDF partition table, read as the cloud reads it (firmware-1.md
    §11.6): the magic AA 50, the MD5 entry checked when there, closed by 32 x FF within 0xC00 B; None when it does not
    read."""
    out = []
    for i in range(0, min(len(table), FLASH_TABLE_MAX), 32):
        e = table[i:i + 32]
        if len(e) < 32:
            return None
        if e == b"\xff" * 32:
            return out or None
        if e[:2] == b"\xeb\xeb":
            if e[2:16] != b"\xff" * 14 or hashlib.md5(table[:i]).digest() != e[16:32]:
                return None
            continue
        if e[:2] != b"\xaa\x50":
            return None
        out.append((e[2], e[3], int.from_bytes(e[4:8], "little")))
    return None


def flash_table_app_offset(table):
    """The offset of the boot partition the ESP-IDF writes the app into (parttool --partition-boot-default: the
    factory, else the ota_0) of a partition table; None when the table does not read or has no app partition."""
    t = flash_table(table)
    if t is None:
        return None
    slots = {sub: off for typ, sub, off in reversed(t) if typ == 0 and sub in (0x00, 0x10)}
    return slots.get(0x00, slots.get(0x10))


# the chip of an image's extended header (esp_image_header_t.chip_id, u16 at +12): the cloud's table (firmware-1.md §3.1)
FLASH_CHIP_IDS = {"esp32": 0x0000, "esp32s2": 0x0002, "esp32c3": 0x0005, "esp32s3": 0x0009, "esp32c2": 0x000C,
                  "esp32c6": 0x000D, "esp32h2": 0x0010, "esp32p4": 0x0012, "esp32c5": 0x0017}


def flash_pack_body(parts, chip=None):
    """The body of the flash pack (firmware-1.md §11.8): "DVFU", the format 1, the number of parts and each part (kind
    u8, offset u32, size u32 and the bytes; the app with no bytes), read and checked before anything goes: the
    bootloader of `chip` (when known), the table that reads, the app in its boot partition, and the otadata whenever
    the table has the partition (without it a board that made an OTA keeps booting the old image)."""
    kinds = [k for k, _, _ in parts]
    if kinds.count("app") != 1 or len(set(kinds)) != len(kinds) or not 1 <= len(parts) <= 8:
        raise Fail(USAGE, "o pacote leva cada tipo uma vez, e o app sempre (sem arquivo: os bytes são os da release); "
                          "nada foi enviado")
    body = bytearray(b"DVFU" + bytes([1, len(parts)]))
    app_off = next(o for k, o, _ in parts if k == "app")
    for kind, off, path in sorted(parts, key=lambda x: x[1]):
        data = b""
        if path is not None:
            try:
                with open(path, "rb") as f:
                    data = f.read(FLASH_PART_MAX + 1)
            except OSError as e:
                raise Fail(USAGE, f"não consegui ler {path}: {e.strerror or e}; nada foi enviado")
            if not data or len(data) > FLASH_PART_MAX:
                raise Fail(USAGE, f"{path}: a parte {kind} tem de 1 B a {FLASH_PART_MAX // 1024} KB; nada foi enviado")
            if kind == "bootloader" and chip in FLASH_CHIP_IDS and (
                    len(data) < 24 or data[0] != 0xE9 or int.from_bytes(data[12:14], "little") != FLASH_CHIP_IDS[chip]):
                raise Fail(USAGE, f"{path} não é um bootloader do {chip} (o chip_id do cabeçalho); nada foi enviado")
            if kind == "table":
                t = flash_table(data) if len(data) <= FLASH_TABLE_MAX else None
                at = flash_table_app_offset(data) if t else None
                if at is None:
                    raise Fail(USAGE, f"{path} não é uma tabela de partições do ESP-IDF que se lê; nada foi enviado")
                if at != app_off:
                    raise Fail(USAGE, f"o app vai em 0x{at:x} pela tabela, e não em 0x{app_off:x}; nada foi enviado")
                if any(typ == 1 and sub == 0x00 for typ, sub, _ in t) and "otadata" not in kinds:
                    raise Fail(USAGE, "a tabela tem a partição otadata: o pacote leva o otadata inicial "
                                      "(ota_data_initial.bin, ou o boot_app0.bin do Arduino); nada foi enviado")
        body += bytes([FLASH_KINDS[kind]]) + off.to_bytes(4, "little") + len(data).to_bytes(4, "little") + data
    return bytes(body)


def send_flash_pack(a, key, number, variant, body, what):
    """POST /v1/products/<pk>/firmware/releases/<n>/flash-pack?variant=K: the cloud checks it (firmware-1.md §11.5),
    signs the manifest and keeps the parts."""
    return firmware_call(a, key, "POST", ("releases", str(number), "flash-pack"), what, "release",
                         [("variant", str(variant))], body, "application/octet-stream", (201,))


def release_number(text):
    if not re.fullmatch(r"[0-9]{1,10}", text) or not 1 <= int(text) <= 4294967295:
        raise argparse.ArgumentTypeError("o número da release, de 1 a 4294967295")
    return int(text)


def bounded_int(lo, hi):
    """argparse type of a whole number from lo to hi (the phases' limits)."""
    def check(text):
        if not re.fullmatch(r"[0-9]{1,7}", text) or not lo <= int(text) <= hi:
            raise argparse.ArgumentTypeError(f"um número de {lo} a {hi}")
        return int(text)
    return check


def firmware_notes(text):
    """The release notes as the cloud keeps them (FirmwareReleaseNotes.TryNormalize): the line breaks as \\n, the byte
    order mark of a text file dropped, the ends trimmed, None for an empty text; Fail(USAGE) for a control character other than the line break and the tab, or past
    the ceilings."""
    s = text.replace("\r\n", "\n").replace("\r", "\n").lstrip("\ufeff").strip()
    if not s:
        return None
    if any((ord(c) < 0x20 and c not in "\n\t") or 0x7F <= ord(c) < 0xA0 for c in s):
        raise Fail(USAGE, "as notas não aceitam caractere de controle, só a quebra de linha e a tabulação; nada foi "
                          "enviado")
    if len(s) > FIRMWARE_NOTES_MAX or len(s.encode("utf-8")) > FIRMWARE_NOTES_MAX_BYTES:
        raise Fail(USAGE, f"as notas passam do teto ({FIRMWARE_NOTES_MAX} caracteres e {FIRMWARE_NOTES_MAX_BYTES} "
                          f"bytes de UTF-8; estas têm {len(s)} e {len(s.encode('utf-8'))}); nada foi enviado")
    return s


def notes_of(a):
    """--notes or --notes-file (UTF-8, a BOM dropped), normalized and checked; None with neither."""
    if a.notes_file is not None:
        try:
            with open(a.notes_file, "rb") as f:
                raw = f.read(64 * 1024 + 1)
        except OSError as e:
            raise Fail(USAGE, f"não consegui ler {a.notes_file}: {e.strerror or e}; nada foi enviado")
        if len(raw) > 64 * 1024:
            raise Fail(USAGE, f"{a.notes_file} passa do teto das notas ({FIRMWARE_NOTES_MAX} caracteres e "
                              f"{FIRMWARE_NOTES_MAX_BYTES} bytes de UTF-8); nada foi enviado")
        try:
            text = raw.decode("utf-8-sig")
        except UnicodeDecodeError:
            raise Fail(USAGE, f"{a.notes_file} não é texto em UTF-8; nada foi enviado")
        return firmware_notes(text)
    return firmware_notes(a.notes) if a.notes is not None else None


def pattern_type(rx, what):
    def check(text):
        if not rx.fullmatch(text):
            raise argparse.ArgumentTypeError(what)
        return text
    return check


def firmware_refusal(status, headers, raw, what):
    """Fail for an answer of the firmware's routes that is not a success: the same codes as `publish`, and 11 for the
    403 of the cloud (the key's author is not the product's administrator, or the account's plan)."""
    v = body_json(raw)
    err = v.get("error")
    err = err if isinstance(err, str) and err else None
    why = v.get("why")
    why = why if isinstance(why, str) and why else None
    wait = retry_after(headers)
    if status == 401:
        raise Fail(KEY_REFUSED, "chave recusada (401): não é deste produto, venceu, foi revogada, está errada ou a "
                                "conta está suspensa; nada mudou na nuvem")
    if status == 403 and err == "admin_only":
        raise Fail(FORBIDDEN, "a chave não publica nem dispara firmware (403 admin_only): quem a criou não é "
                              "administrador do produto (um desenvolvedor da organização só lê); use uma chave criada "
                              "por um administrador; nada mudou na nuvem")
    if status == 403 and err == "plan_required":
        raise Fail(FORBIDDEN, "o OTA de firmware é só dos planos pagos (403 plan_required): a conta do produto está "
                              "no Grátis; nada mudou na nuvem")
    if status == 403 and err == "capability_required":
        raise Fail(FORBIDDEN, "a conta do produto não tem o perfil de desenvolvedor (403 capability_required); nada "
                              "mudou na nuvem")
    if status == 404 and err == "not_found":
        raise Fail(BUNDLE_REFUSED, f"{what}: não existe neste produto (404); nada mudou na nuvem")
    if status == 404:
        raise Fail(UNEXPECTED, "rota não encontrada (404): o --api aponta para um servidor sem o firmware pela CLI")
    if status in (400, 409, 413, 415, 422):
        detail = {
            "invalid_firmware": lambda: f"o .bin não é uma imagem para o chip ({v.get('check')}"
                                        f"{': ' + why if why else ''})",
            "version_required": lambda: (f"a imagem do core Arduino-ESP32 (project_name {v.get('image_project')}) não "
                                         "traz a versão do produto: passe --version" if v.get("image_project")
                                         else "a imagem do ESP8266 não traz a versão: passe --version"),
            "version_mismatch": lambda: f"o --version ({v.get('version')}) não é o da imagem "
                                        f"({v.get('image_version')}): tire-o ou corrija-o",
            "security_version_rollback": lambda: f"--security-version abaixo do piso do produto ({v.get('min')}): uma "
                                                 "imagem antiga não volta",
            "firmware_key_unknown": lambda: "o --key-id não é uma chave de firmware deste produto",
            "firmware_key_revoked": lambda: "a chave de firmware está revogada: gire-a no portal (Desenvolvedor > o "
                                            "produto > Firmware) e publique de novo",
            "too_large": lambda: f"o .bin passa do teto ({v.get('max')} B)",
            "invalid_notes": lambda: f"as notas: até {v.get('max')} caracteres e {v.get('max_bytes')} bytes de UTF-8, "
                                     "sem caractere de controle além da quebra de linha e da tabulação"
                                     f"{' (' + why + ')' if why else ''}",
            "rollout_open": lambda: f"já há uma implantação aberta neste produto ({v.get('rollout')}): conclua-a "
                                    "antes (devui firmware complete)",
            "release_unavailable": lambda: "a release saiu pela guarda das mais novas e não pode mais ser usada",
            "firmware_storage_full": lambda: f"não cabe no teto de firmware da conta: ela guarda {v.get('used')} B de "
                                             f"{v.get('max')} B, e o envio pede mais {v.get('needed')} B; as releases "
                                             "deste produto que ainda podem sair não abrem espaço bastante, e nada foi "
                                             "apagado",
            "unknown_devices": lambda: "placas que não são deste produto: " + ", ".join(
                str(x) for x in (v.get("devices") or [])[:20]),
            "invalid_target": lambda: f"o alvo é uma placa, uma lista de 1 a {v.get('max')} ou o produto",
            "rollout_state": lambda: f"a implantação está {v.get('state')}, e daí não se faz isso",
            "invalid_phases": lambda: {
                "device_target": "as fases são só da lista e do produto, não de uma placa",
                "limits_without_phases": "os limites das fases (--failure-pct, --failure-min, --phase-minutes) não "
                                         "combinam com --no-phases nem com --device",
            }.get(why or "", f"os limites das fases fora da faixa: --failure-pct de 0 a {v.get('failure_pct_max')}, "
                             f"--failure-min de 1 a {v.get('failure_min_max')}, --phase-minutes de 0 a "
                             f"{v.get('phase_minutes_max')}"),
            "pilot_required": lambda: f"a release {v.get('release')} é de {v.get('chip') or 'ESP8266'}, que não volta "
                                      "sozinha se a imagem nova falhar: antes da lista ou do produto, "
                                      "confirme-a numa placa-piloto (devui firmware rollout --release "
                                      f"{v.get('release')} --device <placa>, espere o applied em devui firmware "
                                      "status e conclua essa implantação)",
            "no_next_phase": lambda: f"a implantação já está na última fase ({v.get('phase')}), ou não vai em fases"
                                     if v.get("phased") else "a implantação não vai em fases: não há fase a avançar",
            "overlapping_revisions": lambda: f"a faixa de revisões da imagem ({revision_text(v.get('rev_min'))} a "
                                             f"{revision_text(v.get('rev_max'))}) encosta na de outra imagem do "
                                             f"{v.get('chip')} na release ({revision_text(v.get('with_rev_min'))} a "
                                             f"{revision_text(v.get('with_rev_max'))}): cada placa casa com uma imagem "
                                             "só; confira as revisões mínima e máxima do build (CONFIG_ESP_REV_MIN_FULL "
                                             "e CONFIG_ESP_REV_MAX_FULL)",
            "variant_mismatch": lambda: f"a imagem tem outra {v.get('field')} que a release ({v.get('image')}, e a "
                                        f"release tem {v.get('release')}): as imagens de uma release têm a mesma "
                                        "versão, security_version e chave",
            "release_in_rollout": lambda: f"a release {v.get('release')} já foi implantada e não recebe outra imagem: "
                                          "publique uma release nova com todas as imagens",
            "revision_mismatch": lambda: "placas de uma revisão do chip que a release não tem: " + ", ".join(
                f"{d} ({revision_text(r)})" for d, r in zip((v.get("devices") or [])[:20], v.get("revisions") or [])),
            "conflict": lambda: "outra imagem entrou na release ao mesmo tempo: mande de novo",
            "variant_no_rollback": lambda: "o ESP8266 não volta sozinho se a imagem nova falhar, e a placa-piloto vale "
                                           "para a release inteira: ele vai numa release só dele, sem imagens de outros "
                                           "chips",
            "too_many_variants": lambda: f"uma release tem no máximo {v.get('max')} imagens",
            "attachment_exists": lambda: f"a release já tem um anexo {v.get('name')}: cada nome uma vez",
            "too_many_attachments": lambda: f"uma release tem no máximo {v.get('max')} anexos",
            "invalid_attachment": lambda: f"o anexo está fora da regra ({v.get('field')}: {v.get('why')})",
        }.get(err)
        text = detail() if detail else f"{err or status}{': ' + why if why else ''}"
        raise Fail(BUNDLE_REFUSED, f"{what} pela nuvem ({status}{', ' + err if err else ''}): {text}; nada mudou na "
                                   "nuvem")
    tables_refusal(status, headers, raw, what)


def firmware_answer(status, raw, field, what):
    """The object `field` of a success, or Fail(UNEXPECTED) (an --api that is not the cloud's)."""
    v = body_json(raw)
    obj = v.get(field)
    if not isinstance(obj, (dict, list)):
        raise Fail(UNEXPECTED, f"a nuvem respondeu {status} sem o campo {field} ({what}): o --api aponta para outro "
                               "servidor?")
    return v


def firmware_call(a, key, method, path, what, field, query=None, body=None, content_type=None, ok=(200,)):
    """One request of the firmware's routes with the key (or the OIDC's credential, taken once by the command: the
    token is spent in the exchange)."""
    url = firmware_url(a, *path, query=query)
    headers = {"Authorization": f"Bearer {key}", "Accept": "application/json"}
    if content_type:
        headers["Content-Type"] = content_type
    status, h, raw = request(url, method, headers, body, a.timeout, MAX_FIRMWARE_ANSWER)
    if status not in ok:
        firmware_refusal(status, h, raw, what)
    return firmware_answer(status, raw, field, what)


def show_json(v):
    print(json.dumps(v, ensure_ascii=False, indent=2))


def firmware_image(path):
    """The raw .bin of an app, checked before anything goes: readable, not empty, under the cloud's ceiling, the
    first byte 0xE9."""
    try:
        with open(path, "rb") as f:
            image = f.read(FIRMWARE_MAX + 1)
    except OSError as e:
        raise Fail(USAGE, f"não consegui ler {path}: {e.strerror or e}; nada foi enviado")
    if not image:
        raise Fail(USAGE, f"{path} está vazio; nada foi enviado")
    if len(image) > FIRMWARE_MAX:
        raise Fail(USAGE, f"{path} passa do teto da nuvem ({FIRMWARE_MAX} B, 6 MB); nada foi enviado")
    # the first byte of an app image of the IDF and of the ESP8266's core is 0xE9 (esp_image_header_t.magic)
    if image[0] != 0xE9:
        raise Fail(USAGE, f"{path} não é uma imagem de app (o primeiro byte não é 0xE9: é o .bin do app, não o "
                          "merged nem o .elf?); nada foi enviado")
    return image


def revision_text(n):
    """A chip's revision as the IDF writes it (major * 100 + minor: 3.99); the open end of a range, `*`."""
    return "*" if not isinstance(n, int) or n >= 0xFFFF else f"v{n // 100}.{n % 100}"


def variants_text(r):
    """The variants of a release: the chip and the range of revisions of each, with its size."""
    vs = r.get("variants") if isinstance(r.get("variants"), list) else []
    return "; ".join(f"{v.get('chip')} {revision_text(v.get('rev_min'))} a {revision_text(v.get('rev_max'))} "
                     f"({v.get('image_size')} B)" for v in vs if isinstance(v, dict))


def attachment_file(path):
    """The attachment's binary (22/11): any content (the board does not read it), readable, not empty, under the
    cloud's ceiling."""
    try:
        with open(path, "rb") as f:
            data = f.read(FIRMWARE_MAX + 1)
    except OSError as e:
        raise Fail(USAGE, f"não consegui ler {path}: {e.strerror or e}; nada foi enviado")
    if not data:
        raise Fail(USAGE, f"{path} está vazio; nada foi enviado")
    if len(data) > FIRMWARE_MAX:
        raise Fail(USAGE, f"{path} passa do teto da nuvem ({FIRMWARE_MAX} B, 6 MB); nada foi enviado")
    return data


def attachments_text(r):
    """The attachments of a release: the name, the version and the size of each."""
    xs = r.get("attachments") if isinstance(r.get("attachments"), list) else []
    return "; ".join(f"{x.get('name')} {x.get('version')} ({x.get('image_size')} B)" for x in xs if isinstance(x, dict))


def attach_command(a, attachments, number):
    """The command that sends the attachments still missing into release `number` (--attach-to)."""
    words = ["devui", "firmware", "publish", "--attach-to", str(number)]
    for name, version, path in attachments:
        words += ["--attach", f"{name}:{version}:{path}"]
    words += ["--project-key", a.project_key]
    for name, value in (("--key-file", a.key_file), ("--oidc-token-file", a.oidc_token_file)):
        if value is not None and value != "-":
            words += [name, str(value)]
    if a.api != DEFAULT_API:
        words += ["--api", a.api]
    return " ".join(shlex.quote(w) for w in words)


def variant_command(a, images, number):
    """The command that sends the images still missing into release `number` (--variant-of), with what the release
    needs again: the project's key, the API when not the default, the credential's file, and the version, the
    security_version and the key's id when given."""
    words = ["devui", "firmware", "publish", *(p for p, _ in images), "--chip", a.chip, "--variant-of", str(number),
             "--project-key", a.project_key]
    for name, value in (("--version", a.version), ("--security-version", a.security_version), ("--key-id", a.key_id),
                        ("--key-file", a.key_file), ("--oidc-token-file", a.oidc_token_file)):
        if value is not None and value != "-":
            words += [name, str(value)]
    if a.api != DEFAULT_API:
        words += ["--api", a.api]
    return " ".join(shlex.quote(w) for w in words)


def firmware_publish(a):
    """POST /v1/products/<pk>/firmware/releases?chip=..: the raw .bin; the cloud checks it, signs it with the
    product's firmware key and keeps it as the next release. With more than one .bin (or --variant-of), the first
    makes the release and the others join it as variants, each for its range of the chip's revisions (?variant_of=N,
    D3 of the hub's proposal of 20/11): the same version, security_version and key; the notes and the commit go with
    the first. Each --attach then joins the release as an attachment (?attachment_of=N&name=..&version=.., the hub's
    proposal of 22/11): a binary the board writes into a data partition before the app; --attach-to N with no .bin
    adds them to release N."""
    attachments = list(a.attach or [])
    if not a.files and a.attach_to is None:
        raise Fail(USAGE, "passe o .bin do app, ou --attach-to com --attach; nada foi enviado")
    if a.attach_to is not None and (a.files or a.variant_of is not None or a.chip or a.version or a.notes
                                    or a.notes_file or a.commit or a.key_id or a.security_version is not None):
        raise Fail(USAGE, "--attach-to só leva --attach (o anexo usa a versão, a security_version e a chave da "
                          "release); nada foi enviado")
    if a.attach_to is not None and not attachments:
        raise Fail(USAGE, "--attach-to sem --attach; nada foi enviado")
    if a.files and not a.chip:
        raise Fail(USAGE, "--chip: obrigatório com o .bin do app; nada foi enviado")
    if len({n for n, _, _ in attachments}) != len(attachments):
        raise Fail(USAGE, "--attach: cada nome uma vez; nada foi enviado")
    if a.chip == "esp8266" and attachments:
        raise Fail(USAGE, "o ESP8266 não recebe anexos (só o ESP-IDF, pelo modo URL); nada foi enviado")
    if a.chip == "esp8266" and a.version is None:
        raise Fail(USAGE, "a imagem do ESP8266 não traz a versão: passe --version; nada foi enviado")
    images = [(path, firmware_image(path)) for path in a.files]
    blobs = [attachment_file(path) for _, _, path in attachments]
    # the flash packs (24/11): one build folder per image, in the order of the images, read before anything goes
    packs = []
    if len(a.flash_pack or []) > len(images):
        raise Fail(USAGE, "--flash-pack: no máximo uma pasta de build por .bin, na ordem dos .bin; nada foi enviado")
    for d in a.flash_pack or []:
        parts, chip = flash_parts_of_build(d)
        if chip is not None and chip != a.chip:
            raise Fail(USAGE, f"o build de {d} é do {chip}, e a release do {a.chip}; nada foi enviado")
        packs.append((d, flash_pack_body(parts, a.chip)))
    notes = notes_of(a)
    if a.variant_of is not None and (notes is not None or a.commit is not None):
        raise Fail(USAGE, "--notes, --notes-file e --commit são da release: vão com a primeira imagem, não com "
                          "--variant-of; nada foi enviado")
    key = credential(a, "firmware", True)
    common = [(name, str(value)) for name, value in (("version", a.version), ("security_version", a.security_version),
                                                     ("key_id", a.key_id)) if value is not None]
    number, v = a.variant_of if a.attach_to is None else a.attach_to, None
    for i, (path, image) in enumerate(images):
        query = [("chip", a.chip)] + common
        if number is None:
            query += [(name, str(value)) for name, value in (("commit", a.commit), ("notes", notes)) if value is not None]
        else:
            query.append(("variant_of", str(number)))
        try:
            v = firmware_call(a, key, "POST", ("releases",), f"firmware recusado ({path})", "release", query, image,
                              "application/octet-stream", (201,))
        except Fail as e:
            if i > 0:
                # the release keeps the images that went before this one: what is missing goes by --variant-of
                text = str(e)
                if text.endswith("; nada mudou na nuvem"):
                    text = text[:-len("; nada mudou na nuvem")]
                packs_cmd = "".join(f"; e o pacote de gravação de {d} com: devui firmware flash-pack --release {number} "
                                    f"--variant {k} --build {shlex.quote(d)}" for k, (d, _) in enumerate(packs) if k < i)
                raise Fail(e.code, f"{text}; {path} não entrou, e a release {number} ficou como estava antes dela; mande "
                                   f"as que faltam com: {variant_command(a, images[i:], number)}{packs_cmd}")
            raise
        if number is None:
            number = v["release"].get("release")
    for i, ((name, version, path), blob) in enumerate(zip(attachments, blobs)):
        query = [("attachment_of", str(number)), ("name", name), ("version", version)]
        try:
            v = firmware_call(a, key, "POST", ("releases",), f"anexo recusado ({name}, {path})", "release", query, blob,
                              "application/octet-stream", (201,))
        except Fail as e:
            if images or i > 0:
                text = str(e)
                if text.endswith("; nada mudou na nuvem"):
                    text = text[:-len("; nada mudou na nuvem")]
                raise Fail(e.code, f"{text}; o anexo {name} não entrou, e a release {number} ficou como estava antes "
                                   f"dele; mande os que faltam com: {attach_command(a, attachments[i:], number)}")
            raise
    if packs:
        total = len(v["release"].get("variants") or [None])
        first = total - len(images)
        for i, (d, body) in enumerate(packs):
            try:
                v = send_flash_pack(a, key, number, first + i, body, f"pacote de gravação recusado ({d})")
            except Fail as e:
                text = str(e)
                if text.endswith("; nada mudou na nuvem"):
                    text = text[:-len("; nada mudou na nuvem")]
                raise Fail(e.code, f"{text}; a release {number} foi publicada sem o pacote de gravação de {d}: mande-o "
                                   f"com: devui firmware flash-pack --release {number} --variant {first + i} --build "
                                   f"{shlex.quote(d)}")
    r = v["release"]
    show_json(v)
    vs = variants_text(r)
    xs = attachments_text(r)
    say(f"release {r.get('release')} publicada: versão {r.get('version')}, security_version "
        f"{r.get('security_version')}, {r.get('chip')}, {r.get('image_size')} B (sha256 {r.get('image_sha256')}), "
        f"assinada pela chave {r.get('key_id')}{'; imagens: ' + vs if vs else ''}{'; anexos: ' + xs if xs else ''}; "
        f"implante com: devui firmware rollout --release {r.get('release')}", "firmware")
    return OK


def firmware_releases(a):
    """GET /v1/products/<pk>/firmware/releases: the releases kept, the newest first, with the floor."""
    v = firmware_call(a, credential(a, "firmware", True), "GET", ("releases",), "releases", "releases")
    show_json(v)
    n = len(v["releases"])
    say(f"{n} {'release' if n == 1 else 'releases'}, piso da security_version {v.get('security_floor')}", "firmware")
    return OK


def read_devices(path):
    """The boards of --devices: one id a line (blank lines and # comments left out; `-` reads the standard input)."""
    try:
        if path == "-":
            text = sys.stdin.read()
        else:
            with open(path, encoding="utf-8") as f:
                text = f.read()
    except (OSError, UnicodeDecodeError) as e:
        raise Fail(USAGE, f"não consegui ler {path}: {e.__class__.__name__}; nada foi enviado")
    ids, seen = [], set()
    for n, line in enumerate(text.splitlines(), 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        if not DEVICE_ID.fullmatch(line):
            # the line goes in the message, unless it looks like the key or an OIDC token (a list that took the
            # credential by mistake): those never reach an output
            shown = ("(parece uma chave ou um token: não mostrada)"
                     if KEY_LOOKALIKE.search(line) or OIDC_LOOKALIKE.search(line) else repr(line[:70]))
            raise Fail(USAGE, f"{path}, linha {n}: {shown} não é o id de uma placa (de 1 a 64 de a-z e 0-9); "
                              "nada foi enviado")
        if line not in seen:
            seen.add(line)
            ids.append(line)
    if not 1 <= len(ids) <= ROLLOUT_LIST_MAX:
        raise Fail(USAGE, f"{path}: de 1 a {ROLLOUT_LIST_MAX} placas (há {len(ids)}); nada foi enviado")
    return ids


def counts_text(r):
    """The count of each state; the boards without room for the image (no_space, D-OTA42) say why they get no offer."""
    counts = r.get("counts") if isinstance(r.get("counts"), dict) else {}
    text = ", ".join(f"{k} {n}" for k, n in sorted(counts.items())) or "nenhuma placa"
    other = counts.get("other_revision")
    if isinstance(other, int) and other > 0:
        text += (f" ({other} sem imagem para a revisão do chip delas: a release não tem essa variante, e elas ficam "
                 "fora)")
    room = counts.get("no_space")
    if isinstance(room, int) and room > 0:
        text += (f" ({room} sem espaço livre para a imagem: não recebem a oferta enquanto não houver espaço; no "
                 "ESP8266, grave-as por cabo com o layout 4m1m ou 4m2m)")
    return text


# Why a board that waits got no offer yet (the unit's not_offered, 20/12/2026): what it is and what to do about it.
NOT_OFFERED = {
    "ota_off": "o firmware da placa não ligou a atualização remota (devui_ota); grave por cabo um firmware com ela",
    "channel_off": "a placa só baixa pelo canal, e esse modo está desligado na nuvem agora; ela recebe quando voltar",
    "no_mode": "a placa não anuncia nenhum modo de download; grave por cabo um firmware com o devui_ota ligado",
    "key": "a chave que assinou a release não está no firmware da placa; grave por cabo um firmware com a chave do "
           "produto",
    "space_unknown": "a placa não informou o espaço livre para a imagem; atualize o SDK do firmware dela por cabo",
    "attachments": "a release tem anexos, e a placa não os grava (ou só baixa pelo canal)",
}


NOT_OFFERED_LINES = 20  # the lines `firmware status` writes; the rest is in the JSON


def not_offered_text(u):
    """The reason of a unit's not_offered, in words; None with none, or with one this CLI does not know (it says the
    code as it came, if it is a plain word)."""
    why = u.get("not_offered") if isinstance(u, dict) else None
    reason = why.get("reason") if isinstance(why, dict) else None
    if not isinstance(reason, str):
        return None
    if reason == "floor":
        board, release = why.get("device_floor"), why.get("release_floor")
        if isinstance(board, int) and isinstance(release, int):
            return (f"a placa guarda o piso de segurança {board}, acima do da release ({release}); publique com "
                    f"--security-version {board} ou mais, ou regrave a placa por cabo com um firmware de SDK 1.25.0 ou "
                    "mais novo, que zera o piso herdado de outro produto")
        return "o piso de segurança da placa está acima do da release"
    return NOT_OFFERED.get(reason) or (f"motivo {reason}" if re.fullmatch(r"[a-z_]{1,32}", reason) else None)


# The board's own words (devui_fw.h): the reasons of a refusal (FW_REASON) and the errors of a failure (FW_ERROR).
FW_REASONS = {
    1: "ocupado (outra atualização em andamento na placa)",
    2: "pendente (a placa ainda confirma a versão anterior)",
    3: "modo de download que a placa não usa",
    4: "a chave da release não está no firmware da placa",
    5: "release abaixo do piso de segurança da placa",
    6: "sem espaço para a imagem",
    7: "release suspensa na placa depois de falhas seguidas",
    8: "o app da placa recusou",
    9: "adiada pelo app da placa",
}
FW_ERRORS = {
    1: "rede", 2: "resposta HTTP inesperada", 3: "prazo, 30 s sem receber dados", 4: "cabeçalho do firmware inválido",
    5: "chave desconhecida", 6: "assinatura inválida", 7: "firmware de outro chip", 8: "abaixo do piso de segurança",
    9: "oferta inválida", 10: "tamanho diferente do anunciado", 11: "imagem inválida",
    12: "conteúdo corrompido, hash diferente", 13: "erro ao gravar na flash", 14: "falta de memória",
    15: "pedaço fora da janela", 16: "interrompida por um reinício",
    17: "a versão nova não ficou saudável e foi revertida", 18: "reiniciou antes de confirmar e foi revertida",
}


def failure_text(u):
    """The unit's failures in words (its last_failure, which the next status does not hide): how many, the last one's
    error and where the download had stopped; None with none kept."""
    f = u.get("last_failure") if isinstance(u, dict) else None
    if not isinstance(f, dict):
        return None
    n = u.get("failures") if isinstance(u.get("failures"), int) and u.get("failures") > 0 else 1
    code = f.get("error")
    name = FW_ERRORS.get(code) if isinstance(code, int) else None
    error = f"o erro {code} ({name})" if name else (f"o erro {code}" if isinstance(code, int) else "erro não informado")
    at = f.get("progress")
    where = f" aos {at} % do download" if isinstance(at, int) and 0 <= at <= 100 else ""
    kind = "revertida" if f.get("state") == 6 else "falhou"
    return f"{kind} {n} {'vez' if n == 1 else 'vezes'}, a última com {error}{where}"


def refusal_text(u):
    """Why the board refused the offer, in words, while it is deferred or refused: the reason of its last FW_STATUS when
    that one is a refusal; None otherwise."""
    last = u.get("last_status") if isinstance(u, dict) else None
    if u.get("state") not in ("deferred", "refused") or not isinstance(last, dict) or last.get("state") != 2:
        return None
    reason = last.get("reason")
    name = FW_REASONS.get(reason) if isinstance(reason, int) else None
    if name is None:
        return None
    again = " (a nuvem oferece de novo)" if u.get("state") == "deferred" else ""
    return f"recusou a oferta: {name}{again}"


def phase_text(r):
    """The phase of a rollout in phases ("fase 2 de 3, até 6 placas"), and why it is paused (by hand, or the
    automatic stop with its rate, D-OTA29); empty for one at once and active."""
    parts = []
    sizes = r.get("phase_sizes") if isinstance(r.get("phase_sizes"), list) else []
    if r.get("phased") is True and isinstance(r.get("phase"), int):
        n = r["phase"]
        size = sizes[n - 1] if 0 < n <= len(sizes) else None
        parts.append(f"fase {n} de {max(len(sizes), n)}" + (f", até {size} placas" if size is not None else ""))
    elif r.get("phased") is False:
        parts.append("sem fases (todas de uma vez)")
    if r.get("state") == "paused":
        if r.get("paused_reason") == "failure_rate":
            failing, population = r.get("stopped_failing"), r.get("stopped_population")
            rate = (f": {failing} de {population} placas das fases abertas falharam ou reverteram"
                    if isinstance(failing, int) and isinstance(population, int) else "")
            parts.append(f"pausada pela parada automática{rate} (limite {r.get('failure_pct')} %); confira as placas "
                         "antes de retomar (devui firmware resume): retomar aceita as falhas que já houve")
        else:
            parts.append("pausada à mão")
    return "; ".join(parts)


def rollout_line(r):
    extra = phase_text(r)
    return (f"implantação {r.get('id')}, release {r.get('release')}: {r.get('state')}"
            f"{'; ' + extra if extra else ''}; {counts_text(r)}")


def firmware_rollout(a):
    """POST /v1/products/<pk>/firmware/rollouts {release, target, devices}: one board, a list or the whole product."""
    if a.devices == "-" and "-" in (a.key_file, a.oidc_token_file):
        # one standard input for two things: the list would swallow the key (and show it in its error)
        raise Fail(USAGE, "--devices - e --key-file - (ou --oidc-token-file -) leem os dois da entrada padrão: ponha a "
                          "lista ou a credencial num arquivo; nada foi enviado")
    if a.product:
        target, devices = "product", []
    elif a.device is not None:
        target, devices = "device", [a.device]
    else:
        target, devices = "list", read_devices(a.devices)
    body = {"release": a.release, "target": target}
    if devices:
        body["devices"] = devices
    limits = {"failure_pct": a.failure_pct, "failure_min": a.failure_min, "phase_minutes": a.phase_minutes}
    asked = {k: v for k, v in limits.items() if v is not None}
    if (a.no_phases or asked) and target == "device":
        raise Fail(USAGE, "as fases são só da lista e do produto: --no-phases e os limites não valem com --device; "
                          "nada foi enviado")
    if a.no_phases and asked:
        raise Fail(USAGE, "--no-phases manda a todas de uma vez: não combina com --failure-pct, --failure-min nem "
                          "--phase-minutes; nada foi enviado")
    if a.no_phases:
        # a list and the product go in phases by default (D-OTA28): all at once only when said
        body["phased"] = False
    elif asked:
        body["phased"] = True
        body.update(asked)
    data = json.dumps(body, ensure_ascii=True, separators=(",", ":")).encode("ascii")
    v = firmware_call(a, credential(a, "firmware", True), "POST", ("rollouts",), "implantação recusada", "rollout", None, data, "application/json",
                      (201,))
    r = v["rollout"]
    show_json(v)
    extra = phase_text(r)
    say(f"implantação {r.get('id')} da release {r.get('release')} ({r.get('version')}) aberta: {r.get('devices')} "
        f"placas{'; ' + extra if extra else ''}; acompanhe com: devui firmware status {r.get('id')}", "firmware")
    return OK


def current_text(c):
    """The product's current version (22/12), the one the boards that arrive later get, and why it is suspended."""
    text = f"versão vigente: release {c.get('release')} ({c.get('version')})"
    if c.get("suspended_at") is None:
        return text
    if c.get("suspended_reason") == "failure_rate":
        return (f"{text}, suspensa pela parada automática: {c.get('stopped_failing')} de {c.get('stopped_population')} "
                "placas falharam ou reverteram; veja no portal antes de retomar")
    return f"{text}, suspensa à mão"


def firmware_status(a):
    """Without an id, GET .../rollouts (the product's rollouts, the newest first); with one, GET .../rollouts/<id>,
    every page of the boards' state (500 a page, by `next`), joined in one answer."""
    key = credential(a, "firmware", True)
    if a.rollout is None:
        v = firmware_call(a, key, "GET", ("rollouts",), "implantações", "rollouts")
        show_json(v)
        n = len(v["rollouts"])
        say(f"{n} {'implantação' if n == 1 else 'implantações'}", "firmware")
        for r in v["rollouts"][:10]:
            if isinstance(r, dict):
                say(rollout_line(r), "firmware")
        if isinstance(v.get("current"), dict):
            say(current_text(v["current"]), "firmware")
        return OK
    query, units, v = None, [], None
    for _ in range(MAX_ROLLOUT_PAGES):
        v = firmware_call(a, key, "GET", ("rollouts", a.rollout), "implantação", "rollout", query)
        page = v.get("units") if isinstance(v.get("units"), list) else []
        units += page
        nxt = v.get("next")
        if not isinstance(nxt, str) or not DEVICE_ID.fullmatch(nxt) or not page:
            break
        query = [("after", nxt)]
    v["units"], v["next"] = units, None
    show_json(v)
    say(rollout_line(v["rollout"]), "firmware")
    held = [(u.get("device_id"), not_offered_text(u)) for u in units if isinstance(u, dict)]
    held = [(d, why) for d, why in held if why and isinstance(d, str) and DEVICE_ID.fullmatch(d)]
    for d, why in held[:NOT_OFFERED_LINES]:
        say(f"placa {d} sem oferta: {why}", "firmware")
    if len(held) > NOT_OFFERED_LINES:
        say(f"e mais {len(held) - NOT_OFFERED_LINES} placas sem oferta (o motivo de cada uma está no not_offered do "
            "JSON)", "firmware")
    # the refusals and the failures, in the board's words: "deferred" alone hid a board busy with a download, and the
    # error of a failure went away with the next status
    notes = []
    for u in units:
        if isinstance(u, dict) and isinstance(u.get("device_id"), str) and DEVICE_ID.fullmatch(u["device_id"]):
            notes += [(u["device_id"], text) for text in (refusal_text(u), failure_text(u)) if text]
    for d, text in notes[:NOT_OFFERED_LINES]:
        say(f"placa {d}: {text}", "firmware")
    if len(notes) > NOT_OFFERED_LINES:
        say(f"e mais {len(notes) - NOT_OFFERED_LINES} linhas de recusas e falhas (no last_status e no last_failure do "
            "JSON)", "firmware")
    return OK


def firmware_move(a):
    """POST .../rollouts/<id>/pause|resume|complete|advance (advance: the next phase by hand, D-OTA32). A completed
    rollout to the whole product becomes the current version if the cloud says so; --no-current: it does not."""
    body = (b'{"current":false}', "application/json") if getattr(a, "no_current", False) else (None, None)
    v = firmware_call(a, credential(a, "firmware", True), "POST", ("rollouts", a.rollout, a.action), "implantação recusada",
                      "rollout", None, *body)
    r = v["rollout"]
    show_json(v)
    done = {"pause": "pausada (as ofertas novas param; o download já aceito termina)", "resume": "retomada",
            "complete": "concluída", "advance": "na fase seguinte, aberta à mão"}[a.action]
    extra = phase_text(r)
    say(f"implantação {r.get('id')} {done}{'; ' + extra if extra else ''}; {counts_text(r)}", "firmware")
    current = v.get("current")
    if a.action == "complete" and isinstance(current, dict) and current.get("rollout") == r.get("id"):
        say(f"a release {r.get('release')} é a versão vigente do produto: as placas abaixo dela a recebem, as conectadas "
            "agora e as outras ao conectar", "firmware")
    return OK


def firmware_flash_pack(a):
    """The flash pack of a release already published (firmware-1.md §11): from an ESP-IDF build folder (--build) or
    part by part (--part, the Arduino and the ESP8266); the app is the release's (or the variant's)."""
    if bool(a.build) == bool(a.part):
        raise Fail(USAGE, "passe --build (a pasta do build do ESP-IDF) ou as partes com --part; nada foi enviado")
    parts, chip = flash_parts_of_build(a.build) if a.build else (list(a.part), None)
    body = flash_pack_body(parts, chip)
    v = send_flash_pack(a, credential(a, "firmware", True), a.release, a.variant, body, "pacote de gravação recusado")
    show_json(v)
    say(f"pacote de gravação da release {a.release} (variante {a.variant}) guardado: a release grava pelo cabo no "
        "portal", "firmware")
    return OK


def firmware(a):
    return {"publish": firmware_publish, "flash-pack": firmware_flash_pack, "releases": firmware_releases, "rollout": firmware_rollout,
            "status": firmware_status}.get(a.action, firmware_move)(a)


def owner_only(path):
    """None once only the current user reads `path`, or why not. On POSIX the 0o600 of keygen's os.open does it. On
    Windows that mode is only the read-only flag and the file takes the folder's ACL: outside the profile (D:\\, a
    shared folder) every user of the machine reads it (seen in the review of f3/assinatura: "Usuários autenticados"
    and "Usuários" on a key in D:\\). There the file gets a protected DACL with one entry, the current user's SID
    (whoami) with full control: nothing inherited from the folder, no other entry (advapi32 by ctypes, part of
    Windows and of Python)."""
    if os.name != "nt":
        return None
    import ctypes
    from ctypes import wintypes
    try:
        r = subprocess.run(["whoami", "/user", "/fo", "csv", "/nh"], capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError) as e:
        return e.__class__.__name__
    sid = r.stdout.strip().rsplit(",", 1)[-1].strip('"') if r.returncode == 0 else ""
    if not re.fullmatch(r"S-1-[0-9-]+", sid):
        return "whoami não deu o SID do usuário"
    adv = ctypes.WinDLL("advapi32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    adv.ConvertStringSecurityDescriptorToSecurityDescriptorW.argtypes = [
        wintypes.LPCWSTR, wintypes.DWORD, ctypes.POINTER(ctypes.c_void_p), ctypes.c_void_p]
    adv.GetSecurityDescriptorDacl.argtypes = [
        ctypes.c_void_p, ctypes.POINTER(wintypes.BOOL), ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(wintypes.BOOL)]
    adv.SetNamedSecurityInfoW.argtypes = [
        wintypes.LPCWSTR, ctypes.c_int, wintypes.DWORD, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
        ctypes.c_void_p]
    adv.SetNamedSecurityInfoW.restype = wintypes.DWORD
    kernel.LocalFree.argtypes = [ctypes.c_void_p]
    sd = ctypes.c_void_p()
    # D:P = a protected DACL (no inheritance); FA = all the file's rights; SDDL revision 1
    if not adv.ConvertStringSecurityDescriptorToSecurityDescriptorW(f"D:P(A;;FA;;;{sid})", 1, ctypes.byref(sd), None):
        return f"SDDL recusado ({ctypes.get_last_error()})"
    try:
        present, defaulted, dacl = wintypes.BOOL(), wintypes.BOOL(), ctypes.c_void_p()
        if not adv.GetSecurityDescriptorDacl(sd, ctypes.byref(present), ctypes.byref(dacl), ctypes.byref(defaulted)):
            return f"DACL não lida ({ctypes.get_last_error()})"
        # SE_FILE_OBJECT = 1; DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION
        err = adv.SetNamedSecurityInfoW(os.path.abspath(path), 1, 0x00000004 | 0x80000000, None, None, dacl, None)
    finally:
        kernel.LocalFree(sd)
    return None if err == 0 else f"SetNamedSecurityInfo deu {err}"


def keygen(path):
    """A new signing key in `path` (never over a file there), readable only by its owner; prints the public key. The
    file is closed to everyone else before the key goes in it; when that cannot be done, no key is written."""
    seed = devui_sign.new_seed()
    try:
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    except FileExistsError:
        print(f"devui keygen: {path} já existe; nada foi escrito (uma chave nunca é sobrescrita)", file=sys.stderr)
        return USAGE
    except OSError as e:
        print(f"devui keygen: não consegui criar {path}: {e.strerror or e}", file=sys.stderr)
        return USAGE
    os.close(fd)
    why = owner_only(path)
    if why is not None:
        os.remove(path)
        print(f"devui keygen: não consegui deixar {path} legível só por você ({why}); nada foi escrito. Use uma pasta "
              "do seu perfil num disco NTFS", file=sys.stderr)
        return USAGE
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(devui_sign.private_pem(seed))
    print(f"devui keygen: chave privada em {path}: guarde-a só nesta máquina (ou no segredo do CI); ela nunca vai à "
          "nuvem")
    show_public(seed)
    return OK


def show_public(seed):
    public = devui_sign.public_key(seed)
    print(f"impressão: {devui_sign.fingerprint(public).hex()}")
    print("chave pública (cole no portal, em Desenvolvedor > o produto > Chaves de assinatura):")
    print(devui_sign.public_b64(public))
    print(devui_sign.public_pem(public), end="")


def pubkey(path):
    try:
        seed = read_sign_key(path)
    except Fail as e:
        print(f"devui pubkey: {e}", file=sys.stderr)
        return e.code
    show_public(seed)
    return OK


def contract_parser(sub, cmd, credentials):
    """The parser of `devui schema` (a file of `format` 2) or of `devui contract` (`format` 1)."""
    schema = cmd == "schema"
    what, the, of_it, these = (("esquema", "o esquema", "do esquema", "os esquemas") if schema else
                               ("contrato", "o contrato", "do contrato", "os contratos"))
    co = sub.add_parser(cmd, allow_abbrev=False,
                        help="o esquema, o que a placa tem e o que ela faz: confere (check), gera o código (gen), registra no produto "
                             "(push), cria a versão seguinte (next), mostra (get) e ajusta as frequências (set)" if schema else
                             "o formato anterior do esquema (\"format\": 1), para quem já o usa: os mesmos comandos")
    cosub = co.add_subparsers(dest="action", required=True)
    cp = cosub.add_parser("check", allow_abbrev=False, help=f"confere {the}, sem rede")
    cp.add_argument("files", nargs="+", metavar="file", help=f"o JSON {of_it}; com mais de um, versões do mesmo {what}")
    cp = cosub.add_parser("gen", allow_abbrev=False, help="gera o código da placa e o módulo da página, sem rede")
    cp.add_argument("files", nargs="+", metavar="file",
                    help="o JSON do esquema, só o arquivo que você edita: as versões publicadas entram sozinhas" if schema else
                         "o JSON do contrato, uma ou mais versões dele")
    cp.add_argument("--c", metavar="OUT.h", help="o código da placa, em C e C++, da versão mais alta")
    cp.add_argument("--js", metavar="OUT.js", help="o módulo ES da página, com todas as versões")
    only = "" if schema else " (só de um esquema)"
    cp.add_argument("--ts", metavar="OUT.d.ts", help=f"os tipos do módulo, para o editor completar os nomes{only}; "
                                                     "ao lado do --js e com o mesmo nome")
    cp.add_argument("--rust", metavar="OUT.rs", help=f"o código da placa em Rust, da versão mais alta{only}; num projeto do "
                                                     "cargo, o devui_build::schema do build.rs já o gera")
    cp.add_argument("--check", action="store_true", help="não grava: sai com 1 se um arquivo está desatualizado")
    cp = cosub.add_parser("push", allow_abbrev=False, help=f"confere {the} aqui e registra a versão dele no produto")
    cp.add_argument("file", help=f"o JSON {of_it}")
    credentials(cp)
    cp = cosub.add_parser("next", allow_abbrev=False, help="dá ao arquivo do esquema o número da versão seguinte, sem mudar mais nada")
    cp.add_argument("file", help="o JSON do esquema" + ("" if schema else " (formato 2)"))
    contract_name = pattern_type(re.compile(devui_contract.NAME), f"o nome de um {what}")
    cp = cosub.add_parser("get", allow_abbrev=False, help=f"mostra {these} do produto, ou uma versão, em JSON")
    cp.add_argument("--name", type=contract_name, help=f"o nome {of_it} (com --version)")
    cp.add_argument("--version", type=bounded_int(1, 65535), help=f"a versão {of_it} (com --name)")
    cp.add_argument("--out", metavar="FILE", help="grava a versão neste arquivo, em vez de mostrá-la")
    credentials(cp)
    cp = cosub.add_parser("set", allow_abbrev=False, help="ajusta as frequências em vigor, sem firmware novo")
    cp.add_argument("--name", type=contract_name, required=True, help=f"o nome {of_it}")
    cp.add_argument("--device", type=pattern_type(DEVICE_ID, "o id de uma placa, de 1 a 64 de a-z e 0-9"),
                    help="só para esta placa (sem ele, para o produto)")
    for kind in ("screen", "history"):
        cp.add_argument(f"--{kind}", action="append", metavar="CHAVE=VALOR",
                        help=f"um valor do ajuste, repetível: {', '.join(CONTRACT_RATES[kind])}")
    cp.add_argument("--defaults", action="store_true", help=f"tira o ajuste: volta ao que {the} diz")
    credentials(cp)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv[:1] == ["units"]:
        import devui_units
        return devui_units.main(argv[1:])
    # the key on the command line is visible in the process list: refused before parsing, never echoed
    if any(KEY_LOOKALIKE.search(x) for x in argv):
        say(f"a chave não vai na linha de comando (fica visível na lista de processos): use a variável {KEY_ENV} ou "
            "--key-file; nada foi enviado. Se ela ficou no histórico do shell, revogue-a no portal")
        return USAGE
    if any(OIDC_LOOKALIKE.search(x) for x in argv):
        say(f"o token OIDC não vai na linha de comando (fica visível na lista de processos): use a variável "
            f"{OIDC_TOKEN_ENV} ou --oidc-token-file; nada foi enviado")
        return USAGE
    if argv[:1] == ["pack"]:
        return devui_pack.main(argv[1:])
    if argv[:1] in (["keygen"], ["pubkey"]):
        if len(argv) != 2 or argv[1].startswith("-"):
            print(f"uso: devui {argv[0]} <arquivo da chave privada>", file=sys.stderr)
            return USAGE
        return keygen(argv[1]) if argv[0] == "keygen" else pubkey(argv[1])
    ap = argparse.ArgumentParser(prog="devui", allow_abbrev=False,
                                 description="Empacota, publica e despublica a UI de um produto (pack, publish e "
                                             "unpublish), grava as tabelas dele (tables) e publica e implanta o "
                                             "firmware dele (firmware).")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("pack", help="empacota a pasta web/ (as opções do devui_pack.py)", add_help=False)
    sub.add_parser("units", help="pré-registra no produto a placa ligada no cabo (units register)", add_help=False)
    sub.add_parser("keygen", help="cria uma chave de assinatura Ed25519 num arquivo e mostra a pública")
    sub.add_parser("pubkey", help="mostra a chave pública de uma chave de assinatura")

    def credentials(q, apps=False):
        # with apps, an application of several devices may take the product's place
        who = q.add_mutually_exclusive_group(required=True) if apps else q
        who.add_argument("--project-key", help="o project_key do produto (pk_...)", **({} if apps else {"required": True}))
        if apps:
            who.add_argument("--app-product", metavar="ID", help="no lugar do produto, o código do Produto de Aplicação")
            who.add_argument("--app", metavar="ID", help="no lugar do produto, o código da aplicação que não vem de um "
                                                         "Produto de Aplicação")
        q.add_argument("--key-file",
                       help=f"arquivo só com a chave (- lê da entrada padrão); sem ele, a variável {KEY_ENV}")
        q.add_argument("--api", default=DEFAULT_API, help=f"a API da nuvem (padrão: {DEFAULT_API})")
        q.add_argument("--oidc-token-file", help="sem chave: arquivo só com o token OIDC do CI (- lê da entrada "
                                                 f"padrão); sem ele, a variável {OIDC_TOKEN_ENV} ou o GitHub Actions")
        q.add_argument("--oidc-audience", help="o público (aud) do token OIDC pedido ao GitHub Actions (padrão: a "
                                               f"variável {OIDC_AUDIENCE_ENV} ou {DEFAULT_AUDIENCE})")
        q.add_argument("--timeout", type=float, default=60.0, help="segundos de espera pela nuvem (padrão: 60)")

    t = sub.add_parser("tables", allow_abbrev=False,
                       help="as tabelas do banco de dados do produto (P84): grava (push) ou mostra (get)")
    tsub = t.add_subparsers(dest="action", required=True)
    tp = tsub.add_parser("push", allow_abbrev=False,
                         help="confere o arquivo aqui e grava as tabelas no produto (uma versão nova)")
    tp.add_argument("file", help="o JSON das tabelas (a lista de {table, fields, device: {device, account?}, guest?})")
    credentials(tp)
    credentials(tsub.add_parser("get", allow_abbrev=False, help="mostra as tabelas do produto em vigor, em JSON"))
    fe = sub.add_parser("fetch", allow_abbrev=False,
                        help="os destinos das requisições pela nuvem do produto: grava (push) ou mostra (get)")
    fesub = fe.add_subparsers(dest="action", required=True)
    fp = fesub.add_parser("push", allow_abbrev=False, help="grava a lista de destinos no produto (uma versão nova)")
    fp.add_argument("file", help="o JSON da lista ([{host, path_prefix?, methods, headers?, content_type?, "
                                 "max_bytes?, min_interval_s?}])")
    credentials(fp)
    credentials(fesub.add_parser("get", allow_abbrev=False, help="mostra a lista de destinos do produto, em JSON"))
    ph = sub.add_parser("phone", allow_abbrev=False,
                        help="os recursos do celular que o produto ou a aplicação declara: grava (push) ou mostra (get)")
    phsub = ph.add_subparsers(dest="action", required=True)
    pp = phsub.add_parser("push", allow_abbrev=False,
                          help="grava a declaração inteira no produto ou na aplicação (uma versão nova); um recurso fora do "
                               "arquivo para em todos os celulares")
    pp.add_argument("file", help="o JSON da declaração ({phone: {notice|alarm|alert|location|sos|ble: {pt, en, "
                                 "services? (só no ble)}}, kinds?: {tipo: {pt, en}}, version?}); na aplicação, só alarm, "
                                 "location e ble, sem kinds")
    credentials(pp, apps=True)
    credentials(phsub.add_parser("get", allow_abbrev=False,
                                 help="mostra a declaração do produto ou da aplicação em vigor, em JSON"), apps=True)
    for cmd in ("schema", "contract"):  # the same command by its two names, each with the help of its own file
        contract_parser(sub, cmd, credentials)
    credentials(sub.add_parser("unpublish", allow_abbrev=False,
                               help="tira do ar a publicação do produto em vigor, em todos os dispositivos dele"))
    p = sub.add_parser("publish", allow_abbrev=False, help="publica a UI na nuvem pela chave de publicação do produto")
    p.add_argument("source", help="a pasta web/ (empacotada aqui) ou o bundle.dvu já empacotado")
    p.add_argument("--project-key", required=True, help="o project_key do produto (pk_...)")
    p.add_argument("--key-file", help=f"arquivo só com a chave (- lê da entrada padrão); sem ele, a variável {KEY_ENV}")
    p.add_argument("--api", default=DEFAULT_API, help=f"a API da nuvem (padrão: {DEFAULT_API})")
    p.add_argument("--oidc-token-file", help="sem chave: arquivo só com o token OIDC do CI (- lê da entrada padrão); "
                                             f"sem ele, a variável {OIDC_TOKEN_ENV} ou o GitHub Actions")
    p.add_argument("--oidc-audience", help="o público (aud) do token OIDC pedido ao GitHub Actions (padrão: a "
                                           f"variável {OIDC_AUDIENCE_ENV} ou {DEFAULT_AUDIENCE})")
    p.add_argument("--timeout", type=float, default=60.0, help="segundos de espera pela nuvem (padrão: 60)")
    p.add_argument("--sign-key", help="arquivo da chave privada Ed25519 que assina o manifesto (devui keygen); sem "
                                      f"ele, a variável {SIGN_KEY_ENV}; sem nenhum, a publicação vai sem assinatura")
    p.add_argument("--version", default="0.0.0", help="a versão da interface no manifesto assinado (padrão: 0.0.0)")
    p.add_argument("--security-version", type=devui_pack.security_version,
                   help="a versão de segurança no manifesto assinado (F3 T4.4, só com --sign-key): a nuvem recusa a "
                        "publicação abaixo da maior que o produto já aceitou")
    p.add_argument("--acoes", help="as ações com nome (B18), um JSON que vai no manifesto; sem ele, o acoes.json ao "
                                   "lado da pasta web/, se houver")
    p.add_argument("--min-firmware", metavar="V",
                   help="só para as placas no firmware V (o FW_VERSION do HELLO) ou mais novo; as outras seguem com a "
                        "publicação de antes que atendem")
    ap_ = sub.add_parser("app", allow_abbrev=False,
                         help="as versões de um Produto de Aplicação (a interface de vários dispositivos)")
    asub = ap_.add_subparsers(dest="action", required=True)

    def app_args(q):
        q.add_argument("--app-product", required=True, metavar="ID", help="o código do Produto de Aplicação")
        q.add_argument("--key-file",
                       help=f"arquivo só com a chave (- lê da entrada padrão); sem ele, a variável {KEY_ENV}")
        q.add_argument("--api", default=DEFAULT_API, help=f"a API da nuvem (padrão: {DEFAULT_API})")
        q.add_argument("--timeout", type=float, default=60.0, help="segundos de espera pela nuvem (padrão: 60)")

    q = asub.add_parser("publish", allow_abbrev=False, help="guarda uma versão nova (não chega a ninguém até liberar)")
    q.add_argument("source", help="a pasta web/ (empacotada aqui) ou o bundle.dvu já empacotado")
    q.add_argument("--requires", action="append", metavar="APELIDO=V", help="o firmware mínimo de um dispositivo")
    q.add_argument("--use", action="append", metavar="APELIDO", help="a versão usa só estes dispositivos (padrão: todos)")
    q.add_argument("--release", action="store_true", help="libera em seguida para todas as aplicações")
    app_args(q)
    q = asub.add_parser("release", allow_abbrev=False, help="libera uma versão às aplicações dos clientes")
    q.add_argument("number", type=int)
    q.add_argument("--percent", type=bounded_int(1, 100), default=100, help="a parte das aplicações, que só aumenta "
                                                                          "(padrão: 100)")
    app_args(q)
    q = asub.add_parser("withdraw", allow_abbrev=False, help="retira uma versão, de vez")
    q.add_argument("number", type=int)
    app_args(q)
    app_args(asub.add_parser("versions", allow_abbrev=False, help="as versões e os dispositivos, em JSON"))
    fw = sub.add_parser("firmware", allow_abbrev=False,
                        help="o firmware do produto pela nuvem (OTA): publica a release e dispara a implantação")
    fsub = fw.add_subparsers(dest="action", required=True)
    fp = fsub.add_parser("publish", allow_abbrev=False,
                         help="sobe o .bin cru do app; a nuvem confere, assina com a chave de firmware do produto e "
                              "guarda como a próxima release")
    fp.add_argument("files", nargs="*", metavar="file",
                    help="o .bin do app (o build/<projeto>.bin do IDF ou o .bin do Arduino; não o merged). Com mais de "
                         "um, o primeiro cria a release e os outros entram nela como variantes, cada um para a sua "
                         "faixa de revisões do chip (a P4 v1.x e a v3.x, por exemplo)")
    fp.add_argument("--chip", choices=FIRMWARE_CHIPS, help="o chip-alvo, o nome do HELLO (obrigatório com o .bin)")
    fp.add_argument("--version", type=firmware_version,
                    help="a versão da release (obrigatória no ESP8266; no IDF, se vier, tem de ser a da imagem)")
    fp.add_argument("--security-version", type=devui_pack.security_version,
                    help="a security_version da release (padrão: o piso do produto); a nuvem recusa abaixo do piso")
    fp.add_argument("--key-id", type=pattern_type(FIRMWARE_KEY_ID, "16 hex minúsculos"),
                    help="assina com esta chave de firmware do produto: a release de transição, depois de girar a "
                         "chave, assinada pela anterior")
    fp.add_argument("--commit", type=pattern_type(FIRMWARE_COMMIT, "até 64 de [0-9A-Za-z._/-]"),
                    help="o commit do código, guardado com a release")
    fp.add_argument("--variant-of", type=release_number,
                    help="põe as imagens na release deste número, como variantes (antes de qualquer implantação dela)")
    fp.add_argument("--attach", action="append", type=attach_spec, metavar="NOME:VERSÃO:ARQUIVO",
                    help="um anexo da release (a imagem de um coprocessador, c6:1.2.0:build/c6.bin), que a placa grava "
                         "na partição de dados <nome>_0/<nome>_1 antes do app; repetível, até 4 (docs/ota.md, "
                         "\"Anexos da release\")")
    fp.add_argument("--attach-to", type=release_number,
                    help="põe os --attach na release deste número, sem .bin (antes de qualquer implantação dela)")
    notas = fp.add_mutually_exclusive_group()
    notas.add_argument("--notes", help=f"as notas da release, texto simples (até {FIRMWARE_NOTES_MAX} caracteres): "
                                       "o dono as vê no app e nos e-mails da atualização; não vão à placa")
    notas.add_argument("--notes-file", help="as notas da release lidas de um arquivo de texto em UTF-8 (no lugar de "
                                            "--notes)")
    fp.add_argument("--flash-pack", action="append", metavar="PASTA",
                    help="a pasta do build do ESP-IDF (com o flasher_args.json) de cada .bin, na ordem dos .bin: o "
                         "pacote de gravação pelo cabo no portal (bootloader, tabela e otadata; docs/ota.md, "
                         "\"Gravação pelo cabo\")")
    credentials(fp)
    fk = fsub.add_parser("flash-pack", allow_abbrev=False,
                         help="o pacote de gravação pelo cabo de uma release já publicada (bootloader, tabela, "
                              "otadata e os offsets; o app é o da release)")
    fk.add_argument("--release", required=True, type=release_number, help="o número da release")
    fk.add_argument("--variant", type=bounded_int(0, 7), default=0,
                    help="a variante da release (0, a primeira imagem, sem variantes)")
    fk.add_argument("--build", metavar="PASTA", help="a pasta do build do ESP-IDF, com o flasher_args.json")
    fk.add_argument("--part", action="append", type=flash_part_spec, metavar="TIPO:OFFSET[:ARQUIVO]",
                    help="uma parte, no lugar de --build (Arduino, PlatformIO, ESP8266): bootloader:0x0:boot.bin, "
                         "table:0x8000:partitions.bin, otadata:0xe000:boot_app0.bin e app:0x10000 (sem arquivo)")
    credentials(fk)
    credentials(fsub.add_parser("releases", allow_abbrev=False, help="as releases do produto, em JSON"))
    fr = fsub.add_parser("rollout", allow_abbrev=False,
                         help="dispara a implantação de uma release (uma aberta por produto)")
    fr.add_argument("--release", required=True, type=release_number, help="o número da release (de firmware publish)")
    alvo = fr.add_mutually_exclusive_group(required=True)
    alvo.add_argument("--product", action="store_true", help="todas as placas do produto, e as que chegarem depois")
    alvo.add_argument("--device", type=pattern_type(DEVICE_ID, "o id de uma placa, de 1 a 64 de a-z e 0-9"),
                      help="uma placa")
    alvo.add_argument("--devices", help=f"um arquivo com os ids das placas, um por linha, até {ROLLOUT_LIST_MAX} "
                                        "(- lê da entrada padrão)")
    fr.add_argument("--no-phases", action="store_true",
                    help="a lista ou o produto de uma vez, sem fases (o padrão é em fases: 1 %% -> 10 %% -> 100 %%, com "
                         "a parada automática)")
    fr.add_argument("--failure-pct", type=bounded_int(0, FAILURE_PCT_MAX),
                    help="a parada automática: mais que esta %% das placas das fases abertas falhou ou reverteu "
                         "(padrão 5)")
    fr.add_argument("--failure-min", type=bounded_int(1, FAILURE_MIN_MAX),
                    help="as placas que a taxa pede antes de valer e as que cada fase acrescenta no mínimo (padrão 3)")
    fr.add_argument("--phase-minutes", type=bounded_int(0, PHASE_MINUTES_MAX),
                    help="o tempo mínimo de cada fase, em minutos (padrão 60)")
    credentials(fr)
    fs = fsub.add_parser("status", allow_abbrev=False,
                         help="sem id, as implantações do produto; com o id, a implantação e o estado de cada placa")
    fs.add_argument("rollout", nargs="?", type=pattern_type(ROLLOUT_ID, "o id de uma implantação"))
    credentials(fs)
    for action, text in (("pause", "pausa a implantação (as ofertas novas param)"), ("resume", "retoma a implantação"),
                         ("complete", "conclui a implantação (libera o produto para a próxima)"),
                         ("advance", "abre a fase seguinte à mão, sem esperar (as placas da fase aberta desligadas)")):
        fm = fsub.add_parser(action, allow_abbrev=False, help=text)
        fm.add_argument("rollout", type=pattern_type(ROLLOUT_ID, "o id de uma implantação"))
        if action == "complete":
            fm.add_argument("--no-current", action="store_true",
                            help="não torna a release a versão vigente do produto (a que as placas que chegam depois "
                                 "recebem)")
        credentials(fm)
    try:
        a = ap.parse_args(argv)
    except SystemExit as e:
        return USAGE if e.code else OK
    try:
        if a.cmd == "tables":
            return tables_push(a) if a.action == "push" else tables_get(a)
        if a.cmd == "fetch":
            return fetch_push(a) if a.action == "push" else fetch_get(a)
        if a.cmd == "phone":
            return phone_push(a) if a.action == "push" else phone_get(a)
        if a.cmd in ("contract", "schema"):
            return contract(a)
        if a.cmd == "unpublish":
            return unpublish(a)
        if a.cmd == "firmware":
            return firmware(a)
        if a.cmd == "app":
            return app(a)
        return publish(a)
    except Fail as e:
        say(str(e), a.cmd)
        return e.code


if __name__ == "__main__":
    sys.exit(main())
