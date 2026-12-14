/*
 * Test firmware of the F3 T8.1 (vault mode, scope §10.3): measures, with the IDF's mbedTLS,
 *   - X25519 (mbedTLS ECP, the default path) and X25519 (Everest/HACL*, shipped in mbedTLS 3rdparty) against
 *     ECDH P-256: key generation and shared secret;
 *   - ECDSA P-256 sign/verify (the identity key that attests the X25519 key);
 *   - the device side (responder) of a Noise XXpsk3 handshake, built from the same primitives: 1 keygen, 3 DH,
 *     the HKDFs, hashes and AEAD calls the pattern asks for (not a Noise library: the cost of its operations);
 *   - AEAD per message (AES-256-GCM, ChaCha20-Poly1305) at 64, 256, 1024 and 4096 bytes;
 *   - RAM per session (heap before/after the transport state) and the heap/stack peak of one handshake.
 * Every timed operation runs 1 warm-up + N times, timed by the CPU cycle counter; lines start with "T81|". The counter
 * is 32 bits: it wraps every 2^32 / f s (11.9 s at 360 MHz), and the longest operation takes under 1 s, so the unsigned
 * difference of one run is exact. A timed call that returns an error counts as a failure, so a call that gave up
 * early never passes for a fast one.
 * Positive controls: the two X25519 implementations agree on the same keys, the RFC 7748 §6.1 vector, both sides of
 * P-256 agree, ECDSA verifies and rejects a flipped hash, GCM and ChaCha20-Poly1305 reject a flipped tag. A failure
 * prints "T81|FAIL". How to build, run and read it: README.md of this folder.
 * Not part of the published SDK (tools/medicao).
 */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_cpu.h"
#include "esp_chip_info.h"
#include "esp_clk_tree.h"
#include "esp_private/esp_clk.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_idf_version.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "mbedtls/version.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/gcm.h"
#include "mbedtls/chachapoly.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/sha256.h"
#include "mbedtls/md.h"

/* Everest/HACL* Curve25519, built by the IDF's mbedtls component (3rdparty/everest) but not wired to ECDH there. */
void Hacl_Curve25519_crypto_scalarmult(uint8_t *mypublic, uint8_t *secret, uint8_t *basepoint);

#define N 30
#define OUT "T81|"

static uint32_t s_cyc[N];
static uint32_t s_mhz;
static int s_fail;

static int rng(void *p, unsigned char *out, size_t len)
{
    (void)p;
    esp_fill_random(out, len);
    return 0;
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void report(const char *op, const char *detail)
{
    qsort(s_cyc, N, sizeof(s_cyc[0]), cmp_u32);
    double med = ((double)s_cyc[N / 2 - 1] + s_cyc[N / 2]) / 2.0 / s_mhz;
    double p95 = (double)s_cyc[(95 * N + 99) / 100 - 1] / s_mhz; /* nearest rank */
    printf(OUT "R|%s|%s|n=%d|med_us=%.1f|p95_us=%.1f|min_us=%.1f|max_us=%.1f\n", op, detail, N, med, p95,
           (double)s_cyc[0] / s_mhz, (double)s_cyc[N - 1] / s_mhz);
}

static void check(int ok, const char *what)
{
    printf(OUT "%s|%s\n", ok ? "OK" : "FAIL", what);
    if (!ok) s_fail++;
}

#define TIME(op, detail, body)                                                     \
    do {                                                                           \
        for (int _i = -1; _i < N; _i++) {                                          \
            uint32_t _t0 = esp_cpu_get_cycle_count();                              \
            body;                                                                  \
            uint32_t _t1 = esp_cpu_get_cycle_count();                              \
            if (_i >= 0) s_cyc[_i] = _t1 - _t0;                                    \
            vTaskDelay(1);                                                         \
        }                                                                          \
        report(op, detail);                                                        \
    } while (0)

/* ---------------------------------------------------------------- key agreement abstraction */

enum { K_X25519_ECP, K_X25519_EVEREST, K_P256, K_COUNT };
static const char *KNAME[K_COUNT] = {"x25519_mbedtls_ecp", "x25519_everest", "p256_mbedtls"};

typedef struct {
    mbedtls_mpi d;
    mbedtls_ecp_point Q;
    uint8_t priv[32];
    uint8_t pub[65];
    size_t publen;
} key_t_;

static mbedtls_ecp_group s_g25519, s_gp256;

static void key_init(key_t_ *k)
{
    memset(k, 0, sizeof(*k));
    mbedtls_mpi_init(&k->d);
    mbedtls_ecp_point_init(&k->Q);
}

static void key_free(key_t_ *k)
{
    mbedtls_mpi_free(&k->d);
    mbedtls_ecp_point_free(&k->Q);
}

static const uint8_t BASE9[32] = {9};

static int key_gen(int kind, key_t_ *k)
{
    int r = 0;
    switch (kind) {
    case K_X25519_ECP:
        r = mbedtls_ecdh_gen_public(&s_g25519, &k->d, &k->Q, rng, NULL);
        r |= mbedtls_mpi_write_binary_le(&k->d, k->priv, 32);
        r |= mbedtls_mpi_write_binary_le(&k->Q.X, k->pub, 32);
        k->publen = 32;
        break;
    case K_X25519_EVEREST:
        esp_fill_random(k->priv, 32);
        k->priv[0] &= 248; k->priv[31] &= 127; k->priv[31] |= 64;
        Hacl_Curve25519_crypto_scalarmult(k->pub, k->priv, (uint8_t *)BASE9);
        k->publen = 32;
        break;
    case K_P256:
        r = mbedtls_ecdh_gen_public(&s_gp256, &k->d, &k->Q, rng, NULL);
        r |= mbedtls_ecp_point_write_binary(&s_gp256, &k->Q, MBEDTLS_ECP_PF_UNCOMPRESSED, &k->publen, k->pub,
                                            sizeof(k->pub));
        break;
    }
    return r;
}

/* the peer's public key as bytes -> out[32] */
static int dh(int kind, key_t_ *mine, const uint8_t *peer, size_t peerlen, uint8_t out[32])
{
    int r = 0;
    mbedtls_ecp_point P;
    mbedtls_mpi z;
    switch (kind) {
    case K_X25519_EVEREST:
        Hacl_Curve25519_crypto_scalarmult(out, mine->priv, (uint8_t *)peer);
        return 0;
    case K_X25519_ECP:
    case K_P256:
        mbedtls_ecp_point_init(&P);
        mbedtls_mpi_init(&z);
        if (kind == K_X25519_ECP) {
            r = mbedtls_mpi_read_binary_le(&P.X, peer, 32);
            r |= mbedtls_mpi_lset(&P.Z, 1);
            r |= mbedtls_ecdh_compute_shared(&s_g25519, &z, &P, &mine->d, rng, NULL);
            r |= mbedtls_mpi_write_binary_le(&z, out, 32);
        } else {
            r = mbedtls_ecp_point_read_binary(&s_gp256, &P, peer, peerlen);
            r |= mbedtls_ecdh_compute_shared(&s_gp256, &z, &P, &mine->d, rng, NULL);
            r |= mbedtls_mpi_write_binary(&z, out, 32);
        }
        mbedtls_ecp_point_free(&P);
        mbedtls_mpi_free(&z);
        return r;
    }
    return -1;
}

/* ---------------------------------------------------------------- Noise XXpsk3, responder side */

typedef struct {
    uint8_t ck[32], h[32], k[32];
    int has_k;
    uint64_t n;
} sym_t;

static const mbedtls_md_info_t *s_sha;

static void mix_hash(sym_t *s, const uint8_t *d, size_t n)
{
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, s->h, 32);
    mbedtls_sha256_update(&c, d, n);
    mbedtls_sha256_finish(&c, s->h);
    mbedtls_sha256_free(&c);
}

static void mix_key(sym_t *s, const uint8_t *ikm, size_t n)
{
    uint8_t okm[64];
    mbedtls_hkdf(s_sha, s->ck, 32, ikm, n, NULL, 0, okm, 64);
    memcpy(s->ck, okm, 32);
    memcpy(s->k, okm + 32, 32);
    s->has_k = 1;
    s->n = 0;
}

static void mix_key_and_hash(sym_t *s, const uint8_t *ikm, size_t n)
{
    uint8_t okm[96];
    mbedtls_hkdf(s_sha, s->ck, 32, ikm, n, NULL, 0, okm, 96);
    memcpy(s->ck, okm, 32);
    mix_hash(s, okm + 32, 32);
    memcpy(s->k, okm + 64, 32);
    s->has_k = 1;
    s->n = 0;
}

/* encrypt (or, with dec, the same work as a decrypt: one GCM pass without the tag check) and hash */
static void crypt_and_hash(sym_t *s, const uint8_t *in, size_t n, uint8_t *out, int dec)
{
    if (!s->has_k) {
        memcpy(out, in, n);
        mix_hash(s, out, n);
        return;
    }
    uint8_t iv[12] = {0}, tag[16];
    for (int i = 0; i < 8; i++) iv[4 + i] = (uint8_t)(s->n >> (56 - 8 * i)); /* Noise AESGCM: 32 zero bits, n BE */
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, s->k, 256);
    mbedtls_gcm_crypt_and_tag(&g, dec ? MBEDTLS_GCM_DECRYPT : MBEDTLS_GCM_ENCRYPT, n, iv, 12, s->h, 32, in, out, 16,
                              tag);
    mbedtls_gcm_free(&g);
    s->n++;
    mix_hash(s, dec ? in : out, n + 16);
}

typedef struct {
    mbedtls_gcm_context tx, rx;
    uint64_t ntx, nrx;
    uint8_t h[32];
    uint8_t rs[65];
} session_t;

typedef struct {
    int kind;
    key_t_ s;            /* device static (attested by the P-256 identity) */
    uint8_t re[65], rs[65];
    size_t publen;
    uint8_t psk[32];
} hs_in_t;

static int handshake_responder(hs_in_t *in, session_t *out)
{
    sym_t s = {0};
    uint8_t buf[128] = {0}, dhout[32];
    int r = 0;
    /* exactly HASHLEN bytes, so h is the name itself, not its hash (Noise rev 34 §5.2, InitializeSymmetric) */
    static const char NAME[] = "Noise_XXpsk3_25519_AESGCM_SHA256";
    _Static_assert(sizeof(NAME) - 1 == 32, "the protocol name must be HASHLEN bytes");
    memcpy(s.h, NAME, 32);
    memcpy(s.ck, s.h, 32);
    mix_hash(&s, NULL, 0); /* prologue */
    /* <- e (+ psk mode: MixKey(e)), payload */
    mix_hash(&s, in->re, in->publen);
    mix_key(&s, in->re, in->publen);
    crypt_and_hash(&s, buf, 0, buf, 1);
    /* -> e, ee, s, es, payload */
    key_t_ e;
    key_init(&e);
    r |= key_gen(in->kind, &e);
    mix_hash(&s, e.pub, e.publen);
    mix_key(&s, e.pub, e.publen);
    r |= dh(in->kind, &e, in->re, in->publen, dhout);
    mix_key(&s, dhout, 32);
    crypt_and_hash(&s, in->s.pub, in->s.publen, buf, 0);
    r |= dh(in->kind, &in->s, in->re, in->publen, dhout);
    mix_key(&s, dhout, 32);
    memset(buf, 0x5a, 32);
    crypt_and_hash(&s, buf, 32, buf + 48, 0);
    /* <- s, se, psk, payload */
    uint8_t ct[96] = {0};
    memcpy(ct, in->rs, in->publen);
    memset(ct + in->publen, 0, 16);
    crypt_and_hash(&s, ct, in->publen, buf, 1); /* buf = rs */
    r |= dh(in->kind, &e, in->rs, in->publen, dhout);
    mix_key(&s, dhout, 32);
    mix_key_and_hash(&s, in->psk, 32);
    memset(ct, 0x33, 48);
    crypt_and_hash(&s, ct, 32, buf + 80, 1);
    /* Split */
    uint8_t okm[64];
    mbedtls_hkdf(s_sha, s.ck, 32, NULL, 0, NULL, 0, okm, 64);
    mbedtls_gcm_init(&out->tx);
    mbedtls_gcm_init(&out->rx);
    r |= mbedtls_gcm_setkey(&out->tx, MBEDTLS_CIPHER_ID_AES, okm + 32, 256);
    r |= mbedtls_gcm_setkey(&out->rx, MBEDTLS_CIPHER_ID_AES, okm, 256);
    out->ntx = out->nrx = 0;
    memcpy(out->h, s.h, 32);
    memcpy(out->rs, in->rs, in->publen);
    key_free(&e);
    return r;
}

static void session_free(session_t *s)
{
    mbedtls_gcm_free(&s->tx);
    mbedtls_gcm_free(&s->rx);
}

/* ---------------------------------------------------------------- measurements */

static size_t free8(void) { return heap_caps_get_free_size(MALLOC_CAP_8BIT); }

static void hs_setup(int kind, hs_in_t *in)
{
    key_t_ pe, ps;
    memset(in, 0, sizeof(*in));
    in->kind = kind;
    key_init(&in->s);
    key_init(&pe);
    key_init(&ps);
    key_gen(kind, &in->s);
    key_gen(kind, &pe);
    key_gen(kind, &ps);
    in->publen = in->s.publen;
    memcpy(in->re, pe.pub, pe.publen);
    memcpy(in->rs, ps.pub, ps.publen);
    esp_fill_random(in->psk, 32);
    key_free(&pe);
    key_free(&ps);
}

typedef struct {
    int kind;
    size_t stack_used;
    TaskHandle_t parent;
} stack_job_t;

#define HS_STACK 16384

static void stack_task(void *arg)
{
    stack_job_t *j = arg;
    hs_in_t in;
    session_t ses;
    hs_setup(j->kind, &in);
    handshake_responder(&in, &ses);
    session_free(&ses);
    key_free(&in.s);
    j->stack_used = HS_STACK - uxTaskGetStackHighWaterMark(NULL);
    xTaskNotifyGive(j->parent);
    vTaskDelete(NULL);
}

static void bench_kex(void)
{
    for (int kind = 0; kind < K_COUNT; kind++) {
        key_t_ a, b;
        uint8_t z[32];
        int r = 0;
        key_init(&a);
        key_init(&b);
        r |= key_gen(kind, &b);
        TIME("keygen", KNAME[kind], { key_free(&a); key_init(&a); r |= key_gen(kind, &a); });
        TIME("dh", KNAME[kind], { r |= dh(kind, &a, b.pub, b.publen, z); });
        check(r == 0, "keygen e dh sem erro do mbedTLS");
        key_free(&a);
        key_free(&b);
    }
}

static void bench_ecdsa(void)
{
    mbedtls_mpi d, r, s;
    mbedtls_ecp_point Q;
    uint8_t hash[32];
    mbedtls_mpi_init(&d); mbedtls_mpi_init(&r); mbedtls_mpi_init(&s);
    mbedtls_ecp_point_init(&Q);
    int e = mbedtls_ecp_gen_keypair(&s_gp256, &d, &Q, rng, NULL);
    esp_fill_random(hash, 32);
    TIME("ecdsa_sign", "p256_mbedtls", { e |= mbedtls_ecdsa_sign(&s_gp256, &r, &s, &d, hash, 32, rng, NULL); });
    check(e == 0, "ecdsa_sign sem erro do mbedTLS");
    int ok = 1;
    TIME("ecdsa_verify", "p256_mbedtls", { ok &= mbedtls_ecdsa_verify(&s_gp256, hash, 32, &Q, &r, &s) == 0; });
    check(ok, "ecdsa_verify aceita a assinatura certa");
    hash[0] ^= 1;
    check(mbedtls_ecdsa_verify(&s_gp256, hash, 32, &Q, &r, &s) != 0, "ecdsa_verify recusa o hash trocado");
    mbedtls_mpi_free(&d); mbedtls_mpi_free(&r); mbedtls_mpi_free(&s);
    mbedtls_ecp_point_free(&Q);
}

static void bench_handshake(void)
{
    for (int kind = 0; kind < K_COUNT; kind++) {
        hs_in_t in;
        session_t ses;
        int r = 0;
        hs_setup(kind, &in);
        TIME("handshake_xxpsk3_responder", KNAME[kind], { r |= handshake_responder(&in, &ses); session_free(&ses); });
        check(r == 0, "handshake sem erro do mbedTLS");

        /* heap peak of one handshake (session kept until after the reading). The minimum is kept per heap region,
         * and the sum of the regions' minima can be below the lowest total, so this is an upper bound. */
        size_t before = free8();
        heap_caps_monitor_local_minimum_free_size_start();
        handshake_responder(&in, &ses);
        size_t low = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
        heap_caps_monitor_local_minimum_free_size_stop();
        session_free(&ses);
        printf(OUT "M|handshake_heap_pico|%s|bytes=%u\n", KNAME[kind], (unsigned)(before - low));
        key_free(&in.s);

        /* stack peak of a task that sets up and runs one handshake (the setup's keygen is the handshake's too) */
        stack_job_t j = {.kind = kind, .parent = xTaskGetCurrentTaskHandle()};
        if (xTaskCreatePinnedToCore(stack_task, "hs_stack", HS_STACK, &j, 5, NULL, 0) != pdPASS) {
            check(0, "cria a tarefa da pilha do handshake");
            continue;
        }
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        printf(OUT "M|handshake_pilha_pico|%s|bytes=%u\n", KNAME[kind], (unsigned)j.stack_used);
    }
}

static void bench_session_ram(void)
{
    printf(OUT "M|sizeof|mbedtls_gcm_context=%u|mbedtls_chachapoly_context=%u|session_t=%u\n",
           (unsigned)sizeof(mbedtls_gcm_context), (unsigned)sizeof(mbedtls_chachapoly_context),
           (unsigned)sizeof(session_t));
    /* the idle task frees the stacks of the deleted hs_stack tasks lazily: let it run first, or the heap grows
     * back in the middle of the reading (seen on the ESP32 in software mode) */
    vTaskDelay(pdMS_TO_TICKS(100));
    enum { S = 8 };
    session_t *ss[S];
    uint8_t key[32];
    esp_fill_random(key, 32);
    size_t f0 = free8(), f1 = 0;
    int n = 0, r = 0;
    for (; n < S; n++) {
        ss[n] = malloc(sizeof(session_t));
        if (!ss[n]) break;
        mbedtls_gcm_init(&ss[n]->tx);
        mbedtls_gcm_init(&ss[n]->rx);
        r |= mbedtls_gcm_setkey(&ss[n]->tx, MBEDTLS_CIPHER_ID_AES, key, 256);
        r |= mbedtls_gcm_setkey(&ss[n]->rx, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (n == 0) f1 = free8();
    }
    size_t f8 = free8();
    for (int i = 0; i < n; i++) {
        session_free(ss[i]);
        free(ss[i]);
    }
    size_t fz = free8();
    check(n == S && r == 0, "8 sessoes alocadas sem erro");
    if (n != S) return;
    printf(OUT "M|sessao_ram|aes256gcm|bytes_1=%u|bytes_media_8=%u|heap_volta=%s\n", (unsigned)(f0 - f1),
           (unsigned)((f0 - f8) / S), fz == f0 ? "sim" : "nao");
}

static void bench_aead(void)
{
    static const size_t SZ[] = {64, 256, 1024, 4096};
    uint8_t *in = malloc(4096), *out = malloc(4096), *back = malloc(4096);
    uint8_t key[32], iv[12] = {0}, tag[16], ad[32];
    if (!in || !out || !back) {
        check(0, "buffers da cifra alocados");
        free(in); free(out); free(back);
        return;
    }
    esp_fill_random(key, 32);
    esp_fill_random(in, 4096);
    esp_fill_random(ad, 32);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256);
    mbedtls_chachapoly_context c;
    mbedtls_chachapoly_init(&c);
    mbedtls_chachapoly_setkey(&c, key);
    char d[24];
    for (unsigned i = 0; i < sizeof(SZ) / sizeof(SZ[0]); i++) {
        size_t n = SZ[i];
        int e = 0;
        snprintf(d, sizeof(d), "%uB", (unsigned)n);
        TIME("aes256gcm_cifra", d, { e |= mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, iv, 12, ad, 32, in,
                                                                     out, 16, tag); });
        check(e == 0, "gcm cifra sem erro do mbedTLS");
        int ok = 1;
        TIME("aes256gcm_decifra", d, { ok &= mbedtls_gcm_auth_decrypt(&g, n, iv, 12, ad, 32, tag, 16, out, back) == 0; });
        check(ok && memcmp(back, in, n) == 0, "gcm decifra e confere o tag");
        tag[0] ^= 1;
        check(mbedtls_gcm_auth_decrypt(&g, n, iv, 12, ad, 32, tag, 16, out, back) != 0, "gcm recusa o tag trocado");
        e = 0;
        TIME("chachapoly_cifra", d, { e |= mbedtls_chachapoly_encrypt_and_tag(&c, n, iv, ad, 32, in, out, tag); });
        check(e == 0, "chachapoly cifra sem erro do mbedTLS");
        ok = 1;
        TIME("chachapoly_decifra", d, { ok &= mbedtls_chachapoly_auth_decrypt(&c, n, iv, ad, 32, tag, out, back) == 0; });
        check(ok && memcmp(back, in, n) == 0, "chachapoly decifra e confere o tag");
        tag[0] ^= 1;
        check(mbedtls_chachapoly_auth_decrypt(&c, n, iv, ad, 32, tag, out, back) != 0,
              "chachapoly recusa o tag trocado");
    }
    mbedtls_gcm_free(&g);
    mbedtls_chachapoly_free(&c);
    free(in); free(out); free(back);
}

static void hex2bin(const char *h, uint8_t *b)
{
    for (int i = 0; h[2 * i]; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        b[i] = (uint8_t)v;
    }
}

static void controls(void)
{
    /* RFC 7748 §6.1 on both X25519 implementations */
    uint8_t a[32], b[32], apub_exp[32], k_exp[32], apub[32], bpub[32], k1[32], k2[32];
    hex2bin("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a);
    hex2bin("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b);
    hex2bin("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", apub_exp);
    hex2bin("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", k_exp);
    Hacl_Curve25519_crypto_scalarmult(apub, a, (uint8_t *)BASE9);
    Hacl_Curve25519_crypto_scalarmult(bpub, b, (uint8_t *)BASE9);
    Hacl_Curve25519_crypto_scalarmult(k1, a, bpub);
    check(memcmp(apub, apub_exp, 32) == 0 && memcmp(k1, k_exp, 32) == 0, "everest: vetor da RFC 7748 6.1");
    key_t_ ka;
    key_init(&ka);
    /* mbedTLS reads the scalar as-is (the RFC scalar is not clamped; mbedTLS's ladder needs it clamped) */
    uint8_t ac[32];
    memcpy(ac, a, 32);
    ac[0] &= 248; ac[31] &= 127; ac[31] |= 64;
    mbedtls_mpi_read_binary_le(&ka.d, ac, 32);
    dh(K_X25519_ECP, &ka, bpub, 32, k2);
    check(memcmp(k2, k_exp, 32) == 0, "mbedtls ecp: vetor da RFC 7748 6.1");
    key_free(&ka);

    /* random keys: ECP and Everest agree; both sides agree for each kind */
    for (int kind = 0; kind < K_COUNT; kind++) {
        key_t_ x, y;
        uint8_t zx[32], zy[32];
        key_init(&x);
        key_init(&y);
        key_gen(kind, &x);
        key_gen(kind, &y);
        dh(kind, &x, y.pub, y.publen, zx);
        dh(kind, &y, x.pub, x.publen, zy);
        char what[64];
        snprintf(what, sizeof(what), "%s: os dois lados chegam ao mesmo segredo", KNAME[kind]);
        check(memcmp(zx, zy, 32) == 0, what);
        if (kind == K_X25519_ECP) {
            uint8_t ze[32];
            dh(K_X25519_EVEREST, &x, y.pub, 32, ze);
            check(memcmp(ze, zx, 32) == 0, "x25519: everest e mbedtls ecp dão o mesmo segredo");
        }
        key_free(&x);
        key_free(&y);
    }
}

static void header(void)
{
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    printf(OUT "H|chip=%s|rev=%d.%d|cores=%d|cpu_mhz=%" PRIu32 "|idf=%s|mbedtls=%s|opt=%s\n", CONFIG_IDF_TARGET,
           ci.revision / 100, ci.revision % 100, ci.cores, s_mhz, esp_get_idf_version(), MBEDTLS_VERSION_STRING_FULL,
#if CONFIG_COMPILER_OPTIMIZATION_PERF
           "O2"
#elif CONFIG_COMPILER_OPTIMIZATION_SIZE
           "Os"
#else
           "outro"
#endif
    );
    printf(OUT "H|modo|hw_aes=%d|hw_gcm=%d|hw_mpi=%d|hw_sha=%d|hw_ecc=%d|hw_ecdsa_sign=%d|hw_ecdsa_verify=%d|"
               "nist_optim=%d|fixed_point_optim=%d\n",
#ifdef CONFIG_MBEDTLS_HARDWARE_AES
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_HARDWARE_GCM
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_HARDWARE_MPI
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_HARDWARE_SHA
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_HARDWARE_ECC
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_HARDWARE_ECDSA_SIGN
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_HARDWARE_ECDSA_VERIFY
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_ECP_NIST_OPTIM
           1,
#else
           0,
#endif
#ifdef CONFIG_MBEDTLS_ECP_FIXED_POINT_OPTIM
           1
#else
           0
#endif
    );
}

static void bench_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(6000)); /* time to open the port after the reset */
    s_mhz = esp_clk_cpu_freq() / 1000000;
    s_sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_ecp_group_init(&s_g25519);
    mbedtls_ecp_group_init(&s_gp256);
    mbedtls_ecp_group_load(&s_g25519, MBEDTLS_ECP_DP_CURVE25519);
    mbedtls_ecp_group_load(&s_gp256, MBEDTLS_ECP_DP_SECP256R1);
    int64_t t0 = esp_timer_get_time();
    header();
    controls();
    bench_kex();
    bench_ecdsa();
    bench_handshake();
    bench_session_ram();
    bench_aead();
    printf(OUT "FIM|falhas=%d|heap_livre=%u|s=%.1f\n", s_fail, (unsigned)free8(),
           (esp_timer_get_time() - t0) / 1e6);
    vTaskDelete(NULL);
}

void app_main(void)
{
    xTaskCreatePinnedToCore(bench_task, "test", 16384, NULL, 5, NULL, 0);
}
