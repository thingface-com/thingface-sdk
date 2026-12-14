/* Runs the vectors of the release's attachment (thingface-hub/docs/protocol/vectors/attachment-1.vec, SDK 1.7.0; format
 * in its README) against the core's devui_fw (core/src/devui_fw.c), with the Ed25519 of the ESP-IDF port's HAL
 * (Monocypher) and the SHA-256 of tests/sha256.c.
 * Usage: test_ax_vec <path to attachment-1.vec>
 * axheader/ (the 172 B the cloud signs: devui_fw_ax_header_fields and Monocypher's signature with the seed, read back by
 * the board), axcheck/ (the artifact through devui_fw_ax_pipe_t into a partition in memory, whole and in pieces of 1 to
 * 13 bytes, then the read back and the Ed25519 once more; and once more with the image "already here", which must stop
 * right after the header with no byte written), axoffer/ (devui_fw_attach_read, and the receiver's rule through a whole
 * FW_OFFER). */

#include "devui/devui_fw.h"
#include "devui/devui_rx.h"
#include "devui_ota_ed25519.h"
#include "monocypher-ed25519.h"
#include "sha256.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE 40000
#define ART_MAX 16000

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
    case DEVUI_FW_E_OFFER: return "oferta";
    case DEVUI_FW_E_SIZE: return "tamanho";
    case DEVUI_FW_E_HASH: return "hash";
    case DEVUI_FW_E_FLASH: return "flash";
    default: return "?";
    }
}

typedef struct {
    uint8_t *mem;
    size_t cap, len;
    int begun, writes;
    test_sha256_ctx_t sha;
} part_t;

static int32_t s_begin(void *ctx, uint32_t size)
{
    part_t *s = (part_t *)ctx;
    s->len = 0;
    s->begun = 1;
    return size <= s->cap ? 0 : -1;
}

static int32_t s_write(void *ctx, const uint8_t *d, size_t n)
{
    part_t *s = (part_t *)ctx;
    s->writes++;
    if (s->len + n > s->cap) {
        return -2;
    }
    memcpy(s->mem + s->len, d, n);
    s->len += n;
    return 0;
}

static void s_hb(void *ctx)
{
    test_sha256_init(&((part_t *)ctx)->sha);
}

static void s_hu(void *ctx, const uint8_t *d, size_t n)
{
    test_sha256_update(&((part_t *)ctx)->sha, d, n);
}

static void s_he(void *ctx, uint8_t out[32])
{
    test_sha256_final(&((part_t *)ctx)->sha, out);
}

typedef struct {
    char name[128];
    int failed;
    char expect[MAX_LINE];
    int n_expect;
    uint8_t seed[32];
    devui_fw_ax_header_t h;
    uint8_t keys[4][32];
    uint8_t n_keys;
    uint32_t release, capacity;
    devui_fw_attach_t entry;
    uint8_t *art;
    size_t art_len;
    uint8_t value[ART_MAX];
    size_t value_len;
} acase_t;

static int total, passed;
static devui_crypto_t crypto;

static void run_check(acase_t *c, size_t step, bool have, char *out)
{
    static uint8_t mem[ART_MAX];
    part_t part;
    devui_fw_ax_board_t b;
    devui_fw_sink_t k;
    devui_fw_ax_pipe_t p;
    size_t at = 0, piece = 1;
    uint8_t e = 0;
    memset(&part, 0, sizeof part);
    part.mem = mem;
    part.cap = sizeof mem;
    memset(&b, 0, sizeof b);
    b.keys = (const uint8_t(*)[32])c->keys;
    b.n_keys = c->n_keys;
    b.release = c->release;
    b.entry = &c->entry;
    b.capacity = c->capacity;
    b.have = have;
    k.begin = s_begin;
    k.write = s_write;
    k.hash_begin = s_hb;
    k.hash_update = s_hu;
    k.hash_end = s_he;
    k.ctx = &part;
    devui_fw_ax_pipe_init(&p, &crypto, &b, &k);
    while (at < c->art_len && e == 0u) {
        size_t n = step == 0 ? c->art_len : piece;
        if (n > c->art_len - at) {
            n = c->art_len - at;
        }
        e = devui_fw_ax_pipe_feed(&p, c->art + at, n);
        at += n;
        piece = piece % 13u + 1u;
    }
    if (e == DEVUI_FW_AX_HAVE) {
        /* stopped after the header: nothing opened, nothing written, and the finish says ok */
        if (part.begun || part.writes != 0 || devui_fw_ax_pipe_finish(&p) != 0u) {
            strcpy(out, "have (MAS A PARTIÇÃO FOI TOCADA)");
        } else {
            strcpy(out, "have");
        }
        return;
    }
    if (e == 0u) {
        e = devui_fw_ax_pipe_finish(&p);
    }
    if (e == 0u) {
        uint8_t again[32], msg[DEVUI_FW_AX_SIGNED_MSG_LEN];
        test_sha256(part.mem, part.len, again);
        devui_fw_ax_signed_message(p.head, msg);
        if (part.len != p.hdr.image_size || memcmp(again, p.hdr.image_sha256, 32) != 0) {
            e = DEVUI_FW_E_HASH;
            p.refused = false;
        } else if (!devui_fw_ed25519_verify(&crypto, c->keys[p.key], msg, sizeof msg, p.hdr.signature)) {
            e = DEVUI_FW_E_SIGNATURE;
            p.refused = false;
        }
    }
    if (e == 0u) {
        strcpy(out, "ok");
    } else {
        sprintf(out, "%s %s", p.refused ? "refuse" : "fail", err_name(e));
        if (p.refused && part.begun) {
            strcat(out, " (MAS A PARTIÇÃO FOI ABERTA)");
        }
    }
}

static void check(acase_t *c, const char *actual)
{
    if (c->n_expect == 0) {
        fprintf(stderr, "FAIL %s: sem expect\n", c->name);
        c->failed = 1;
        return;
    }
    if (strcmp(actual, c->expect) != 0) {
        fprintf(stderr, "FAIL %s\n  expected: %s\n  actual:   %s\n", c->name, c->expect, actual);
        c->failed = 1;
    }
}

/* the FW_OFFER of the vector's FW_ATTACH, whole, through the receiver: accepted (true) or 4400 (false) */
static bool rx_takes(const uint8_t *value, size_t vlen)
{
    static uint8_t frame[ART_MAX + 256];
    static const char url[] = "https://r2.example/fw/a.bin";
    uint8_t *p = frame + DEVUI_HDR_SIZE, b4[4], sha[32];
    size_t used = 0, cap = sizeof frame - DEVUI_HDR_SIZE;
    devui_rx_t rx;
    devui_rx_config_t cfg;
    devui_rx_out_t out;
    devui_hdr_t h;
    uint8_t mode = 1;
    memset(sha, 7, sizeof sha);
    devui_put_u32(b4, 7);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_RELEASE, b4, 4);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_MODE, &mode, 1);
    devui_put_u32(b4, 1000);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_SIZE, b4, 4);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_SHA256, sha, 32);
    devui_put_u32(b4, 0);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_SECURITY_VERSION, b4, 4);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_KEY_ID, sha, 8);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_VERSION, "1.0", 3);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_URL, url, (uint16_t)(sizeof url - 1u));
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FW_ATTACH, value, (uint16_t)vlen);
    bool took;
    memset(&h, 0, sizeof h);
    h.type = DEVUI_T_FW_OFFER;
    h.session = 0;
    h.id = 1;
    devui_hdr_encode(&h, frame);
    devui_rx_config_default(&cfg, DEVUI_ROLE_DEVICE);
    cfg.max_rx_frame = (uint32_t)sizeof frame;
    cfg.max_rx_msg = (uint32_t)sizeof frame;
    devui_rx_init(&rx, &cfg);
    devui_rx_set_phase(&rx, DEVUI_PHASE_READY);
    devui_rx_feed(&rx, frame, DEVUI_HDR_SIZE + used, &out);
    took = out.kind == DEVUI_RX_CONTROL;
    if (!took && !(out.kind == DEVUI_RX_ERROR && out.code == 4400u)) {
        fprintf(stderr, "  (o receptor deu %d/%u, nem CONTROL nem 4400)\n", (int)out.kind, (unsigned)out.code);
    }
    devui_rx_deinit(&rx);
    return took;
}

static void end_case(acase_t *c)
{
    static char actual[MAX_LINE];
    if (strncmp(c->name, "axheader/", 9) == 0) {
        uint8_t sk[64], pk[32], seed[32], raw[DEVUI_FW_AX_HEADER_LEN], msg[DEVUI_FW_AX_SIGNED_MSG_LEN];
        devui_fw_ax_header_t back;
        memcpy(seed, c->seed, 32);
        crypto_ed25519_key_pair(sk, pk, seed);
        (void)devui_fw_key_id(&crypto, pk, c->h.key_id);
        c->h.format = 1;
        c->h.header_len = DEVUI_FW_AX_HEADER_LEN;
        devui_fw_ax_header_fields(&c->h, raw);
        devui_fw_ax_signed_message(raw, msg);
        crypto_ed25519_sign(raw + DEVUI_FW_AX_SIGNED_LEN, sk, msg, sizeof msg);
        strcpy(actual, "header ");
        hex(actual + 7, raw, sizeof raw);
        check(c, actual);
        if (devui_fw_ax_header_read(raw, &back) != 0u ||
            !devui_fw_ed25519_verify(&crypto, pk, msg, sizeof msg, raw + DEVUI_FW_AX_SIGNED_LEN)) {
            fprintf(stderr, "FAIL %s: o cabeçalho montado não volta pela leitura da placa\n", c->name);
            c->failed = 1;
        }
    } else if (strncmp(c->name, "axcheck/", 8) == 0) {
        static char other[MAX_LINE];
        run_check(c, 0, false, actual);
        check(c, actual);
        run_check(c, 1, false, other);
        if (strcmp(actual, other) != 0) {
            fprintf(stderr, "FAIL %s: em pedaços deu outra reação\n  inteiro: %s\n  pedaços: %s\n", c->name, actual,
                    other);
            c->failed = 1;
        }
        /* the image "already here": a good header stops the download with nothing written; a bad one refuses as
         * before, since the binding is what the header proves */
        run_check(c, 1, true, other);
        if (strncmp(c->expect, "refuse", 6) == 0 ? strcmp(other, c->expect) != 0 : strcmp(other, "have") != 0) {
            fprintf(stderr, "FAIL %s: com a imagem já na placa: %s\n", c->name, other);
            c->failed = 1;
        }
    } else if (strncmp(c->name, "axoffer/", 8) == 0) {
        devui_fw_attach_t a[DEVUI_FW_ATTACH_MAX];
        uint8_t n = 0, i;
        bool ok = devui_fw_attach_read(c->value, c->value_len, a, &n);
        if (!ok) {
            strcpy(actual, "bad");
        } else {
            char *w = actual;
            w += sprintf(w, "n %u", (unsigned)n);
            for (i = 0; i < n; i++) {
                char nm[40], vr[80], sh[80];
                static char ur[2 * DEVUI_FW_URL_MAX + 1];
                hex(nm, (const uint8_t *)a[i].name, a[i].name_len);
                hex(vr, (const uint8_t *)a[i].version, a[i].version_len);
                hex(sh, a[i].sha256, 32);
                hex(ur, a[i].url, a[i].url_len);
                w += sprintf(w, "\nentry %s %s %lu %s %s", nm, vr, (unsigned long)a[i].size, sh, ur);
            }
        }
        check(c, actual);
        if (c->value_len > 0u && rx_takes(c->value, c->value_len) != ok) {
            fprintf(stderr, "FAIL %s: o receptor %s o FW_OFFER\n", c->name, ok ? "recusou" : "aceitou");
            c->failed = 1;
        }
    } else {
        fprintf(stderr, "FAIL %s: tipo de caso desconhecido\n", c->name);
        c->failed = 1;
    }
    total++;
    passed += !c->failed;
}

static int directive(acase_t *c, const char *l)
{
    int ok = 1;
    if (strncmp(l, "seed ", 5) == 0) {
        ok = unhex(l + 5, c->seed, 32, &ok) == 32 && ok;
    } else if (strncmp(l, "release ", 8) == 0) {
        c->release = (uint32_t)strtoul(l + 8, NULL, 10);
        c->h.release = c->release;
    } else if (strncmp(l, "name ", 5) == 0) {
        size_t n = unhex(l + 5, (uint8_t *)c->h.name, DEVUI_FW_ATTACH_NAME_MAX, &ok);
        c->h.name_len = (uint8_t)n;
        memcpy(c->entry.name, c->h.name, n);
        c->entry.name_len = (uint8_t)n;
    } else if (strncmp(l, "version ", 8) == 0) {
        size_t n = unhex(l + 8, (uint8_t *)c->h.version, DEVUI_FW_VERSION_MAX, &ok);
        c->h.version_len = (uint8_t)n;
        memcpy(c->entry.version, c->h.version, n);
        c->entry.version_len = (uint8_t)n;
    } else if (strncmp(l, "size ", 5) == 0) {
        c->h.image_size = (uint32_t)strtoul(l + 5, NULL, 10);
        c->entry.size = c->h.image_size;
    } else if (strncmp(l, "sha256 ", 7) == 0) {
        ok = unhex(l + 7, c->h.image_sha256, 32, &ok) == 32 && ok;
        memcpy(c->entry.sha256, c->h.image_sha256, 32);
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
    } else if (strncmp(l, "capacity ", 9) == 0) {
        c->capacity = (uint32_t)strtoul(l + 9, NULL, 10);
    } else if (strncmp(l, "artifact ", 9) == 0) {
        c->art_len = unhex(l + 9, c->art, ART_MAX, &ok);
    } else if (strncmp(l, "value ", 6) == 0) {
        c->value_len = unhex(l + 6, c->value, sizeof c->value, &ok);
    } else {
        return 0;
    }
    return ok ? 1 : -1;
}

int main(int argc, char **argv)
{
    static char line[MAX_LINE];
    static acase_t c;
    static uint8_t art[ART_MAX];
    FILE *f;
    int in_case = 0, lineno = 0, bad = 0;
    if (argc != 2) {
        fprintf(stderr, "uso: %s attachment-1.vec\n", argv[0]);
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
            size_t at = strlen(c.expect);
            snprintf(c.expect + at, sizeof c.expect - at, "%s%s", c.n_expect > 0 ? "\n" : "", l + 7);
            c.n_expect++;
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
    printf("%d de %d vetores do anexo ok\n", passed, total);
    return (passed == total && total > 0 && !bad) ? 0 : 1;
}
