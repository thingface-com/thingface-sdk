/* The vault's handshake on the device's side (the responder: message 1 read, message 2 written with the attestation,
 * message 3 read, the Split), on the host with the POSIX port's x25519 and aead (OpenSSL 3) and tests/p256.c's
 * sha256: the median of N runs of handshake/ok of vault-1.vec. A reference only (F3 T8.2); the board's number is the
 * scope's §10.3. The attestation's signature is made once per static key (devui_vault_init), so it is not counted.
 * Usage: bench_vault <vault-1.vec> [N] */

#define _POSIX_C_SOURCE 199309L

#include "devui/devui_noise.h"
#include "devui/devui_posix_vault.h"
#include "devui/devui_vault.h"
#include "p256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    unsigned v;
    while (s[0] != '\0' && s[1] != '\0' && n < cap && sscanf(s, "%2x", &v) == 1) {
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

int main(int argc, char **argv)
{
    static char line[16384];
    uint8_t pro[64], psk[32], s[32], e[32], spub[32], p2[256], m1[64], m2[512], m3[128], out[512], rs[32], k1[32],
        k2[32];
    size_t pl = 0, p2n = 0, m1n = 0, m3n = 0, n, i;
    int in_ok = 0, runs = argc > 2 ? atoi(argv[2]) : 1000;
    double *t;
    devui_crypto_t k;
    FILE *fp;
    if (argc < 2 || runs < 1) {
        fprintf(stderr, "uso: bench_vault <vault-1.vec> [N]\n");
        return 2;
    }
    fp = fopen(argv[1], "r");
    if (fp == NULL) {
        perror(argv[1]);
        return 2;
    }
    while (fgets(line, sizeof line, fp) != NULL) {
        char *l = line, *sp;
        while (*l == ' ') {
            l++;
        }
        l[strcspn(l, "\r\n")] = '\0';
        if (strncmp(l, "case ", 5) == 0) {
            in_ok = strcmp(l + 5, "handshake/ok") == 0;
            continue;
        }
        sp = strchr(l, ' ');
        if (!in_ok || sp == NULL) {
            continue;
        }
        *sp++ = '\0';
        if (strcmp(l, "prologue_r") == 0) {
            pl = unhex(sp, pro, sizeof pro);
        } else if (strcmp(l, "psk_r") == 0) {
            (void)unhex(sp, psk, 32);
        } else if (strcmp(l, "resp_static") == 0) {
            (void)unhex(sp, s, 32);
        } else if (strcmp(l, "resp_ephemeral") == 0) {
            (void)unhex(sp, e, 32);
        } else if (strcmp(l, "payload2") == 0) {
            p2n = unhex(sp, p2, sizeof p2);
        } else if (strcmp(l, "msg1") == 0) {
            m1n = unhex(sp, m1, sizeof m1);
        } else if (strcmp(l, "msg2") == 0) {
            (void)unhex(sp, m2, sizeof m2);
        } else if (strcmp(l, "msg3") == 0) {
            m3n = unhex(sp, m3, sizeof m3);
        }
    }
    fclose(fp);
    memset(&k, 0, sizeof k);
    k.sha256 = test_p256_sha256;
    k.x25519 = devui_posix_x25519;
    k.aead = devui_posix_aead;
    if (k.x25519(NULL, s, NULL, spub) != 0) {
        return 1;
    }
    t = (double *)malloc(sizeof(double) * (size_t)runs);
    if (t == NULL) {
        return 1;
    }
    for (i = 0; i < (size_t)runs; i++) {
        struct timespec a, b;
        devui_noise_resp_t hs;
        int rc;
        clock_gettime(CLOCK_MONOTONIC, &a);
        rc = devui_noise_resp_read1(&hs, &k, pro, pl, m1, m1n, out);
        rc |= devui_noise_resp_write2(&hs, &k, e, s, spub, p2, p2n, out, &n);
        rc |= devui_noise_resp_read3(&hs, &k, psk, m3, m3n, rs, out, k1, k2);
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (rc != 0) {
            fprintf(stderr, "o handshake falhou na rodada %zu\n", i);
            return 1;
        }
        t[i] = (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
    }
    qsort(t, (size_t)runs, sizeof *t, cmp);
    printf("handshake do respondedor (XXpsk3, OpenSSL): N=%d mediana %.3f ms, p10 %.3f ms, p90 %.3f ms, min %.3f ms\n",
           runs, t[runs / 2], t[runs / 10], t[(runs * 9) / 10], t[0]);
    printf("RAM: devui_vault_t %zu B (no devui_conn_t; %u sessões), devui_noise_resp_t %zu B\n", sizeof(devui_vault_t),
           (unsigned)DEVUI_RX_MAX_SESSIONS, sizeof(devui_noise_resp_t));
    free(t);
    return 0;
}
