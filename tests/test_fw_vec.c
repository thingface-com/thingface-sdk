/* Runs the vectors of the firmware's signed envelope (thingface-hub/docs/protocol/vectors/firmware-1.vec, P87; format in
 * its README) against the core's devui_fw (core/src/devui_fw.c), with the Ed25519 of the ESP-IDF port's HAL (Monocypher,
 * ports/esp-idf/devui_ota/devui_ota_ed25519.c) and the SHA-256 of tests/sha256.c.
 * Usage: test_fw_vec <path to firmware-1.vec>
 * The kind of a case comes from its name's prefix: ed25519/ (devui_fw_ed25519_verify), keyid/ (devui_fw_key_id),
 * header/ (the 160 B the cloud signs: devui_fw_header_fields and the signature of Monocypher with the seed) and
 * envelope/ (the artifact through devui_fw_pipe_t into a slot in memory, then, when it passes, the board's checks after
 * the end: the slot read again and its SHA-256, and the Ed25519 once more). Each envelope goes twice, whole and in pieces
 * of 1 to 13 bytes, and both must give the reaction the vector says (README: "em pedaços de qualquer tamanho"). */

#include "devui/devui_fw.h"
#include "devui_ota_ed25519.h"
#include "monocypher-ed25519.h"
#include "sha256.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE 400000
#define ART_MAX 200000

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    test_sha256(data, n, out);
    return DEVUI_OK;
}

static size_t unhex(const char *s, uint8_t *out, size_t cap, int *ok)
{
    size_t n = 0;
    int hi = -1;
    *ok = 1;
    if (strcmp(s, "-") == 0) {
        return 0;
    }
    for (; *s != '\0'; s++) {
        int v;
        if (*s == ' ') {
            continue;
        }
        if (!isxdigit((unsigned char)*s)) {
            *ok = 0;
            return 0;
        }
        v = isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10);
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= cap) {
                *ok = 0;
                return 0;
            }
            out[n++] = (uint8_t)(hi * 16 + v);
            hi = -1;
        }
    }
    if (hi >= 0) {
        *ok = 0;
    }
    return n;
}

static void hex(char *dst, const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        sprintf(dst + 2 * i, "%02x", p[i]);
    }
    dst[2 * n] = '\0';
}

static const char *err_name(uint8_t e)
{
    switch (e) {
    case DEVUI_FW_E_HEADER: return "cabecalho";
    case DEVUI_FW_E_KEY: return "chave";
    case DEVUI_FW_E_SIGNATURE: return "assinatura";
    case DEVUI_FW_E_CHIP: return "chip";
    case DEVUI_FW_E_DOWNGRADE: return "rebaixamento";
    case DEVUI_FW_E_OFFER: return "oferta";
    case DEVUI_FW_E_SIZE: return "tamanho";
    case DEVUI_FW_E_IMAGE: return "imagem";
    case DEVUI_FW_E_HASH: return "hash";
    case DEVUI_FW_E_FLASH: return "flash";
    default: return "?";
    }
}

/* the slot in memory: what begin opened and write appended */
typedef struct {
    uint8_t *mem;
    size_t cap, len;
    int begun;
    test_sha256_ctx_t sha;
} slot_t;

static int32_t s_begin(void *ctx, uint32_t size)
{
    slot_t *s = (slot_t *)ctx;
    s->len = 0;
    s->begun = 1;
    return size <= s->cap ? 0 : -1;
}

static int32_t s_write(void *ctx, const uint8_t *d, size_t n)
{
    slot_t *s = (slot_t *)ctx;
    if (s->len + n > s->cap) {
        return -2;
    }
    memcpy(s->mem + s->len, d, n);
    s->len += n;
    return 0;
}

static void s_hb(void *ctx)
{
    test_sha256_init(&((slot_t *)ctx)->sha);
}

static void s_hu(void *ctx, const uint8_t *d, size_t n)
{
    test_sha256_update(&((slot_t *)ctx)->sha, d, n);
}

static void s_he(void *ctx, uint8_t out[32])
{
    test_sha256_final(&((slot_t *)ctx)->sha, out);
}

typedef struct {
    char name[128];
    int failed;
    char expect[MAX_LINE];
    int has_expect;
    /* ed25519 / keyid */
    uint8_t pub[32];
    uint8_t msg[512];
    size_t msg_len;
    uint8_t sig[64];
    /* header */
    uint8_t seed[32];
    devui_fw_header_t h;
    /* envelope */
    uint8_t keys[4][32];
    uint8_t n_keys;
    uint16_t chip;
    uint32_t floor, space;
    devui_fw_offer_t offer;
    uint8_t *art;
    size_t art_len;
} fcase_t;

static int total, passed;
static devui_crypto_t crypto;

/* the envelope, fed in pieces of `step` bytes (0: whole), into the slot, and the reaction in the vectors' words */
static void run_envelope(fcase_t *c, size_t step, char *out)
{
    static uint8_t mem[ART_MAX];
    slot_t slot;
    devui_fw_board_t b;
    memset(&b, 0, sizeof b); /* rev_known false: the vectors do not check the revision (step 9) */
    devui_fw_sink_t k;
    devui_fw_pipe_t p;
    size_t at = 0, piece = 1;
    uint8_t e = 0;

    memset(&slot, 0, sizeof slot);
    slot.mem = mem;
    slot.cap = sizeof mem;
    b.keys = (const uint8_t(*)[32])c->keys;
    b.n_keys = c->n_keys;
    b.chip = c->chip;
    b.floor = c->floor;
    b.space = c->space;
    b.offer = &c->offer;
    k.begin = s_begin;
    k.write = s_write;
    k.hash_begin = s_hb;
    k.hash_update = s_hu;
    k.hash_end = s_he;
    k.ctx = &slot;
    devui_fw_pipe_init(&p, &crypto, &b, &k);
    while (at < c->art_len && e == 0u) {
        size_t n = step == 0 ? c->art_len : piece;
        if (n > c->art_len - at) {
            n = c->art_len - at;
        }
        e = devui_fw_pipe_feed(&p, c->art + at, n);
        at += n;
        piece = piece % 13u + 1u; /* 1, 2, ..., 13, 1, ... */
    }
    if (e == 0u) {
        e = devui_fw_pipe_finish(&p);
    }
    if (e == 0u) {
        /* after the end (§6): the slot read again, its SHA-256 against the header, and the Ed25519 once more */
        uint8_t again[32], msg[DEVUI_FW_SIGNED_MSG_LEN];
        test_sha256(slot.mem, slot.len, again);
        devui_fw_signed_message(p.head, msg);
        if (slot.len != p.hdr.image_size || memcmp(again, p.hdr.image_sha256, 32) != 0) {
            e = DEVUI_FW_E_HASH;
            p.refused = false;
        } else if (!devui_fw_ed25519_verify(&crypto, c->keys[p.key], msg, sizeof msg, p.hdr.signature)) {
            e = DEVUI_FW_E_SIGNATURE;
            p.refused = false;
        }
    }
    if (e == 0u) {
        char v[80];
        hex(v, (const uint8_t *)p.hdr.version, p.hdr.version_len);
        sprintf(out, "ok release=%lu chip=%u secver=%lu size=%lu version=%s", (unsigned long)p.hdr.release,
                (unsigned)p.hdr.chip, (unsigned long)p.hdr.security_version, (unsigned long)p.hdr.image_size, v);
    } else {
        sprintf(out, "%s %s", p.refused ? "refuse" : "fail", err_name(e));
        /* refused before the first byte written: the slot was never opened (§5) */
        if (p.refused && slot.begun) {
            strcat(out, " (MAS O SLOT FOI ABERTO)");
        }
    }
}

static void check(fcase_t *c, const char *actual)
{
    if (!c->has_expect) {
        fprintf(stderr, "FAIL %s: sem expect\n", c->name);
        c->failed = 1;
        return;
    }
    if (strcmp(actual, c->expect) != 0) {
        fprintf(stderr, "FAIL %s\n  expected: %s\n  actual:   %s\n", c->name, c->expect, actual);
        c->failed = 1;
    }
}

static void end_case(fcase_t *c)
{
    static char actual[MAX_LINE];
    if (strncmp(c->name, "ed25519/", 8) == 0) {
        check(c, devui_fw_ed25519_verify(&crypto, c->pub, c->msg, c->msg_len, c->sig) ? "ok" : "fail");
    } else if (strncmp(c->name, "keyid/", 6) == 0) {
        uint8_t id[8];
        char hx[17];
        (void)devui_fw_key_id(&crypto, c->pub, id);
        hex(hx, id, 8);
        sprintf(actual, "id %s", hx);
        check(c, actual);
    } else if (strncmp(c->name, "header/", 7) == 0) {
        uint8_t sk[64], pk[32], seed[32], raw[DEVUI_FW_HEADER_LEN], msg[DEVUI_FW_SIGNED_MSG_LEN];
        memcpy(seed, c->seed, 32); /* the key pair wipes the seed */
        crypto_ed25519_key_pair(sk, pk, seed);
        (void)devui_fw_key_id(&crypto, pk, c->h.key_id);
        c->h.format = 1;
        c->h.header_len = DEVUI_FW_HEADER_LEN;
        c->h.flags = 0;
        devui_fw_header_fields(&c->h, raw);
        devui_fw_signed_message(raw, msg);
        crypto_ed25519_sign(raw + DEVUI_FW_SIGNED_LEN, sk, msg, sizeof msg);
        strcpy(actual, "header ");
        hex(actual + 7, raw, sizeof raw);
        check(c, actual);
        /* and the board reads back what the cloud built */
        {
            devui_fw_header_t back;
            if (devui_fw_header_read(raw, &back) != 0u ||
                !devui_fw_ed25519_verify(&crypto, pk, msg, sizeof msg, raw + DEVUI_FW_SIGNED_LEN)) {
                fprintf(stderr, "FAIL %s: o cabeçalho montado não volta pela leitura da placa\n", c->name);
                c->failed = 1;
            }
        }
    } else if (strncmp(c->name, "envelope/", 9) == 0) {
        static char other[MAX_LINE];
        run_envelope(c, 0, actual);
        check(c, actual);
        run_envelope(c, 1, other);
        if (strcmp(actual, other) != 0) {
            fprintf(stderr, "FAIL %s: em pedaços deu outra reação\n  inteiro:    %s\n  em pedaços: %s\n", c->name,
                    actual, other);
            c->failed = 1;
        }
    } else {
        fprintf(stderr, "FAIL %s: tipo de caso desconhecido\n", c->name);
        c->failed = 1;
    }
    total++;
    passed += !c->failed;
}

static int directive(fcase_t *c, const char *l)
{
    int ok = 1;
    if (strncmp(l, "pub ", 4) == 0) {
        ok = unhex(l + 4, c->pub, 32, &ok) == 32 && ok;
    } else if (strncmp(l, "msg ", 4) == 0) {
        c->msg_len = unhex(l + 4, c->msg, sizeof c->msg, &ok);
    } else if (strncmp(l, "sig ", 4) == 0) {
        ok = unhex(l + 4, c->sig, 64, &ok) == 64 && ok;
    } else if (strncmp(l, "seed ", 5) == 0) {
        ok = unhex(l + 5, c->seed, 32, &ok) == 32 && ok;
    } else if (strncmp(l, "chip ", 5) == 0) {
        c->chip = (uint16_t)strtoul(l + 5, NULL, 10);
        c->h.chip = c->chip;
    } else if (strncmp(l, "secver ", 7) == 0) {
        c->h.security_version = (uint32_t)strtoul(l + 7, NULL, 10);
    } else if (strncmp(l, "release ", 8) == 0) {
        c->h.release = (uint32_t)strtoul(l + 8, NULL, 10);
    } else if (strncmp(l, "size ", 5) == 0) {
        c->h.image_size = (uint32_t)strtoul(l + 5, NULL, 10);
    } else if (strncmp(l, "sha256 ", 7) == 0) {
        ok = unhex(l + 7, c->h.image_sha256, 32, &ok) == 32 && ok;
    } else if (strncmp(l, "version ", 8) == 0) {
        size_t n = unhex(l + 8, (uint8_t *)c->h.version, DEVUI_FW_VERSION_MAX, &ok);
        c->h.version_len = (uint8_t)n;
        c->h.version[n] = '\0';
    } else if (strncmp(l, "keys ", 5) == 0) {
        const char *p = l + 5;
        c->n_keys = 0;
        while (*p != '\0' && ok) {
            char h[80];
            size_t k = strcspn(p, ",");
            if (k >= sizeof h || c->n_keys >= 4) {
                return 0;
            }
            memcpy(h, p, k);
            h[k] = '\0';
            ok = unhex(h, c->keys[c->n_keys], 32, &ok) == 32 && ok;
            c->n_keys++;
            p += k + (p[k] == ',');
        }
    } else if (strncmp(l, "floor ", 6) == 0) {
        c->floor = (uint32_t)strtoul(l + 6, NULL, 10);
    } else if (strncmp(l, "space ", 6) == 0) {
        c->space = (uint32_t)strtoul(l + 6, NULL, 10);
    } else if (strncmp(l, "offer ", 6) == 0) {
        unsigned long rel, size, sv;
        char sha[80], id[40], ver[80];
        size_t n;
        if (sscanf(l + 6, "%lu %lu %79s %lu %39s %79s", &rel, &size, sha, &sv, id, ver) != 6) {
            return 0;
        }
        c->offer.release = (uint32_t)rel;
        c->offer.size = (uint32_t)size;
        c->offer.security_version = (uint32_t)sv;
        c->offer.mode = DEVUI_FW_MODE_URL;
        ok = unhex(sha, c->offer.sha256, 32, &ok) == 32 && ok;
        ok = ok && unhex(id, c->offer.key_id, 8, &ok) == 8 && ok;
        n = unhex(ver, (uint8_t *)c->offer.version, DEVUI_FW_VERSION_MAX, &ok);
        c->offer.version_len = (uint8_t)n;
        c->offer.version[n] = '\0';
    } else if (strncmp(l, "artifact ", 9) == 0) {
        c->art_len = unhex(l + 9, c->art, ART_MAX, &ok);
    } else {
        return 0;
    }
    return ok ? 1 : -1;
}

int main(int argc, char **argv)
{
    static char line[MAX_LINE];
    static fcase_t c;
    static uint8_t art[ART_MAX];
    FILE *f;
    int in_case = 0, lineno = 0, bad = 0;

    if (argc != 2) {
        fprintf(stderr, "uso: %s firmware-1.vec\n", argv[0]);
        return 2;
    }
    memset(&crypto, 0, sizeof crypto);
    crypto.sha256 = c_sha256;
    crypto.ed25519_verify = devui_ota_ed25519_verify;
    f = fopen(argv[1], "rb");
    if (f == NULL) {
        perror(argv[1]);
        return 2;
    }
    while (fgets(line, sizeof line, f) != NULL) {
        char *l = line, *e;
        lineno++;
        while (*l == ' ' || *l == '\t') {
            l++;
        }
        e = l + strlen(l);
        while (e > l && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) {
            *--e = '\0';
        }
        if (*l == '\0' || *l == '#') {
            continue;
        }
        if (strncmp(l, "case ", 5) == 0) {
            if (in_case) {
                fprintf(stderr, "linha %d: case sem end\n", lineno);
                bad = 1;
            }
            memset(&c, 0, sizeof c);
            c.art = art;
            snprintf(c.name, sizeof c.name, "%s", l + 5);
            in_case = 1;
        } else if (!in_case) {
            fprintf(stderr, "linha %d: fora de um case\n", lineno);
            bad = 1;
        } else if (strcmp(l, "end") == 0) {
            end_case(&c);
            in_case = 0;
        } else if (strncmp(l, "doc ", 4) == 0) {
            continue;
        } else if (strncmp(l, "expect ", 7) == 0) {
            if (c.has_expect) {
                fprintf(stderr, "linha %d: mais de um expect\n", lineno);
                bad = 1;
            }
            snprintf(c.expect, sizeof c.expect, "%s", l + 7);
            c.has_expect = 1;
        } else {
            int r = directive(&c, l);
            if (r <= 0) {
                fprintf(stderr, "linha %d: diretiva %s: %s\n", lineno, r < 0 ? "inválida" : "desconhecida", l);
                bad = 1;
            }
        }
    }
    fclose(f);
    if (in_case) {
        fprintf(stderr, "arquivo terminou dentro de um case\n");
        bad = 1;
    }
    printf("%d de %d vetores do firmware ok\n", passed, total);
    return (passed == total && total > 0 && !bad) ? 0 : 1;
}
