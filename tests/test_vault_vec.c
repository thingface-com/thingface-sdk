/* Runs vault-1.vec (the vault mode, F3 T8.2, P79, spec §13i; a byte-for-byte copy of
 * thingface-hub/docs/protocol/vectors/vault-1.vec) against the core: handshake/... as the responder (devui_noise, the
 * public cacophony vector included: message 1 read, message 2 written with the vector's ephemeral key byte for byte,
 * message 3 read to its result, the hash and the two transport keys); msg/... (devui_vault_seal and devui_vault_open,
 * the last n kept within the case); psk/... (devui_vault_psk_encode, devui_vault_psk_decode); attest/... by a verifier of the
 * test's (the device only makes the attestation; the frame checks it). The HAL's x25519 and aead are the POSIX port's
 * (OpenSSL 3), its sha256 and the P-256 verification tests/p256.c's.
 * Usage: test_vault_vec <path to vault-1.vec> */

#include "devui/devui_noise.h"
#include "devui/devui_posix_vault.h"
#include "devui/devui_vault.h"
#include "p256.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE 32768
#define MAX_KV 32
#define MAX_BYTES 8192

static devui_crypto_t K;
static int total, passed;

typedef struct {
    char key[24];
    char *val;
} kv_t;

typedef struct {
    char name[128];
    kv_t kv[MAX_KV];
    int n_kv;
    int failed;
    /* msg/...: the key and the last n accepted */
    uint8_t mkey[32];
    int has_last;
    uint64_t last;
    char actual[MAX_LINE];
    int pending;
} vcase_t;

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    e = s + strlen(s);
    while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) {
        *--e = '\0';
    }
    return s;
}

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    if (strcmp(s, "-") == 0) {
        return 0;
    }
    while (s[0] != '\0' && s[1] != '\0' && n < cap) {
        unsigned v;
        if (sscanf(s, "%2x", &v) != 1) {
            break;
        }
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static void hex(const uint8_t *b, size_t n, char *out)
{
    size_t i;
    if (n == 0) {
        strcpy(out, "-");
        return;
    }
    for (i = 0; i < n; i++) {
        sprintf(out + 2 * i, "%02x", b[i]);
    }
}

static void fail(vcase_t *c, const char *what, const char *want, const char *got)
{
    if (!c->failed) {
        fprintf(stderr, "FALHOU %s\n", c->name);
    }
    fprintf(stderr, "  %s\n    esperado: %.200s\n    obtido:   %.200s\n", what, want, got);
    c->failed = 1;
}

static const char *get(const vcase_t *c, const char *key)
{
    int i;
    for (i = 0; i < c->n_kv; i++) {
        if (strcmp(c->kv[i].key, key) == 0) {
            return c->kv[i].val;
        }
    }
    return NULL;
}

static size_t getb(vcase_t *c, const char *key, uint8_t *out, size_t cap)
{
    const char *v = get(c, key);
    if (v == NULL) {
        fail(c, key, "(presente)", "(ausente)");
        return 0;
    }
    return unhex(v, out, cap);
}

static void same(vcase_t *c, const char *what, const uint8_t *want, size_t wn, const uint8_t *got, size_t gn)
{
    static char a[2 * MAX_BYTES + 2], b[2 * MAX_BYTES + 2];
    if (wn != gn || (wn > 0 && memcmp(want, got, wn) != 0)) {
        hex(want, wn, a);
        hex(got, gn, b);
        fail(c, what, a, b);
    }
}

/* --- handshake/...: the responder ---------------------------------------------------------------------------------- */

static void run_handshake(vcase_t *c)
{
    static uint8_t pro[256], psk[32], s[32], e[32], spub[32], p1[256], p2[512], p3[256], m1[512], m2[1024], m3[512],
        h[32], ki[32], kr[32], out[1024], rs[32], k1[32], k2[32], isp[32];
    size_t pl = getb(c, "prologue_r", pro, sizeof pro), p1n, p2n, p3n, m1n, m2n = 0, m3n = 0, n = 0;
    const char *res = get(c, "result");
    devui_noise_resp_t hs;
    int rc;
    (void)getb(c, "psk_r", psk, 32);
    (void)getb(c, "resp_static", s, 32);
    (void)getb(c, "resp_ephemeral", e, 32);
    p1n = getb(c, "payload1", p1, sizeof p1);
    p2n = getb(c, "payload2", p2, sizeof p2);
    p3n = getb(c, "payload3", p3, sizeof p3);
    m1n = getb(c, "msg1", m1, sizeof m1);
    if (res == NULL) {
        fail(c, "result", "(presente)", "(ausente)");
        return;
    }
    /* the static public keys, by the HAL's x25519 against the vector's */
    (void)getb(c, "resp_static_pub", h, 32);
    rc = K.x25519(K.ctx, s, NULL, spub);
    same(c, "resp_static_pub", h, 32, spub, rc == DEVUI_OK ? 32u : 0u);
    {
        uint8_t is[32], want[32];
        (void)getb(c, "init_static", is, 32);
        (void)getb(c, "init_static_pub", want, 32);
        rc = K.x25519(K.ctx, is, NULL, isp);
        same(c, "init_static_pub", want, 32, isp, rc == DEVUI_OK ? 32u : 0u);
    }
    rc = devui_noise_resp_read1(&hs, &K, pro, pl, m1, m1n, out);
    if (strcmp(res, "fail 1") == 0) {
        if (rc == DEVUI_OK) {
            fail(c, "msg1", "recusada", "aceita");
        }
        return;
    }
    if (rc != DEVUI_OK) {
        fail(c, "msg1", "aceita", "recusada");
        return;
    }
    same(c, "payload1 lido", p1, p1n, out, m1n - 48u);
    m2n = getb(c, "msg2", m2, sizeof m2);
    m3n = getb(c, "msg3", m3, sizeof m3);
    rc = devui_noise_resp_write2(&hs, &K, e, s, spub, p2, p2n, out, &n);
    same(c, "msg2", m2, m2n, out, rc == DEVUI_OK ? n : 0u);
    rc = devui_noise_resp_read3(&hs, &K, psk, m3, m3n, rs, out, k1, k2);
    if (strcmp(res, "fail 3") == 0) {
        if (rc == DEVUI_OK) {
            fail(c, "msg3", "recusada", "aceita");
        }
        return;
    }
    if (rc != DEVUI_OK) {
        fail(c, "msg3", "aceita", "recusada");
        return;
    }
    same(c, "rs (a estática do iniciador)", isp, 32, rs, 32);
    same(c, "payload3 lido", p3, p3n, out, m3n - 64u);
    (void)getb(c, "hash", h, 32);
    same(c, "hash", h, 32, hs.sym.h, 32);
    (void)getb(c, "k_i2r", ki, 32);
    (void)getb(c, "k_r2i", kr, 32);
    same(c, "k_i2r", ki, 32, k1, 32);
    same(c, "k_r2i", kr, 32, k2, 32);
}

/* --- attest/...: the frame's check (§3.4), with the core's digest ------------------------------------------------- */

static void run_attest(vcase_t *c)
{
    uint8_t dev[16], st[32], pay[256], d[32], id[32];
    size_t pn;
    const char *want = get(c, "expect");
    bool ok;
    (void)getb(c, "device", dev, 16);
    (void)getb(c, "static", st, 32);
    pn = getb(c, "payload", pay, sizeof pay);
    ok = pn == DEVUI_VAULT_ATTEST_LEN && test_p256_sha256(NULL, pay, 65, id) == DEVUI_OK &&
         memcmp(id, dev, 16) == 0 && devui_vault_attest_digest(&K, dev, st, d) == DEVUI_OK &&
         test_p256_verify(NULL, pay, d, pay + 65) == DEVUI_OK;
    if (want == NULL || strcmp(want, ok ? "ok" : "fail") != 0) {
        fail(c, "expect", want != NULL ? want : "(ausente)", ok ? "ok" : "fail");
    }
}

/* --- msg/... and psk/...: steps, each with its expect ---------------------------------------------------------------- */

static void step_seal(vcase_t *c, char *args)
{
    static uint8_t data[MAX_BYTES], env[MAX_BYTES + 32];
    unsigned long long n;
    unsigned flags, iflags;
    char dhex[2 * MAX_BYTES + 2];
    size_t dn;
    if (sscanf(args, "%llu %x %x %s", &n, &flags, &iflags, dhex) != 4) {
        fail(c, "seal", "4 campos", args);
        return;
    }
    dn = unhex(dhex, data, sizeof data);
    if (devui_vault_seal(&K, c->mkey, (uint64_t)n, (uint8_t)flags, (uint8_t)iflags, data, dn, env) != DEVUI_OK) {
        strcpy(c->actual, "(erro)");
    } else {
        hex(env, dn + DEVUI_VAULT_OVERHEAD, c->actual);
    }
    c->pending = 1;
}

static void step_open(vcase_t *c, char *args)
{
    static uint8_t env[MAX_BYTES + 32], out[MAX_BYTES + 32];
    static char ehex[2 * MAX_BYTES + 80];
    unsigned flags;
    uint8_t iflags = 0;
    uint64_t n = 0;
    size_t en;
    devui_vault_open_t r;
    static const char *why[] = {"", "short", "kind", "nonce", "replay", "mac"};
    if (sscanf(args, "%s %x", ehex, &flags) != 2) {
        fail(c, "open", "2 campos", args);
        return;
    }
    en = unhex(ehex, env, sizeof env);
    r = devui_vault_open(&K, c->mkey, c->has_last != 0, c->last, env, en, (uint8_t)flags, &iflags, out, &n);
    if (r == DEVUI_VAULT_OPEN_OK) {
        int k = sprintf(c->actual, "ok %02x ", iflags);
        hex(out + 1, en - DEVUI_VAULT_OVERHEAD, c->actual + k);
        c->has_last = 1;
        c->last = n;
    } else {
        sprintf(c->actual, "drop %s", why[r]);
    }
    c->pending = 1;
}

static void step_psk(vcase_t *c, const char *op, const char *arg)
{
    if (strcmp(op, "encode") == 0) {
        uint8_t psk[32];
        if (unhex(arg, psk, 32) != 32 || devui_vault_psk_encode(&K, psk, c->actual) != DEVUI_OK) {
            strcpy(c->actual, "(erro)");
        }
    } else {
        uint8_t psk[32];
        if (devui_vault_psk_decode(&K, arg, psk)) {
            hex(psk, 32, c->actual);
        } else {
            strcpy(c->actual, "invalid");
        }
    }
    c->pending = 1;
}

static int is_prefix(const vcase_t *c, const char *p)
{
    return strncmp(c->name, p, strlen(p)) == 0;
}

static void end_case(vcase_t *c)
{
    total++;
    if (is_prefix(c, "handshake/")) {
        run_handshake(c);
    } else if (is_prefix(c, "attest/")) {
        run_attest(c);
    }
    if (c->pending) {
        fail(c, "expect", "(um expect)", "(faltou)");
    }
    if (!c->failed) {
        passed++;
    }
}

int main(int argc, char **argv)
{
    static char line[MAX_LINE];
    static vcase_t c;
    FILE *f;
    int in_case = 0, bad = 0, i;
    if (argc != 2) {
        fprintf(stderr, "uso: test_vault_vec <vault-1.vec>\n");
        return 2;
    }
    memset(&K, 0, sizeof K);
    K.sha256 = test_p256_sha256;
    K.x25519 = devui_posix_x25519;
    K.aead = devui_posix_aead;
    f = fopen(argv[1], "r");
    if (f == NULL) {
        perror(argv[1]);
        return 2;
    }
    while (fgets(line, sizeof line, f) != NULL) {
        char *l = trim(line), *sp;
        if (*l == '\0' || *l == '#') {
            continue;
        }
        if (strncmp(l, "case ", 5) == 0) {
            for (i = 0; i < c.n_kv; i++) {
                free(c.kv[i].val);
            }
            memset(&c, 0, sizeof c);
            snprintf(c.name, sizeof c.name, "%s", l + 5);
            in_case = 1;
            continue;
        }
        if (!in_case) {
            bad = 1;
            continue;
        }
        if (strcmp(l, "end") == 0) {
            end_case(&c);
            in_case = 0;
            continue;
        }
        sp = strchr(l, ' ');
        if (sp == NULL) {
            bad = 1;
            continue;
        }
        *sp++ = '\0';
        if (strcmp(l, "doc") == 0) {
            continue;
        }
        if (strcmp(l, "expect") == 0 && (is_prefix(&c, "msg/") || is_prefix(&c, "psk/"))) {
            if (!c.pending) {
                fail(&c, "expect", sp, "(nenhuma reação)");
            } else if (strcmp(sp, c.actual) != 0) {
                fail(&c, "expect", sp, c.actual);
            }
            c.pending = 0;
        } else if (is_prefix(&c, "msg/") && strcmp(l, "key") == 0) {
            (void)unhex(sp, c.mkey, 32);
        } else if (is_prefix(&c, "msg/") && strcmp(l, "seal") == 0) {
            step_seal(&c, sp);
        } else if (is_prefix(&c, "msg/") && strcmp(l, "open") == 0) {
            step_open(&c, sp);
        } else if (is_prefix(&c, "psk/") && (strcmp(l, "encode") == 0 || strcmp(l, "decode") == 0)) {
            step_psk(&c, l, sp);
        } else if (c.n_kv < MAX_KV) {
            snprintf(c.kv[c.n_kv].key, sizeof c.kv[c.n_kv].key, "%s", l);
            c.kv[c.n_kv].val = (char *)malloc(strlen(sp) + 1);
            if (c.kv[c.n_kv].val != NULL) {
                strcpy(c.kv[c.n_kv].val, sp);
                c.n_kv++;
            }
        } else {
            bad = 1;
        }
    }
    fclose(f);
    for (i = 0; i < c.n_kv; i++) {
        free(c.kv[i].val);
    }
    printf("%d de %d casos do vault-1.vec ok\n", passed, total);
    return passed == total && total > 0 && !bad ? 0 : 1;
}
