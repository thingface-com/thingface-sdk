/* The SDK's check of trust orders made outside it (F2 T10.2): the order-N.bin that thingface-ceremony sign-order
 * writes, signed in the tokens, read by devui_order_check as the device reads it, with the P-256 of OpenSSL
 * (tests/p256.c). The device's state comes from the ceremony's folder: its three order keys (order-*.pub.pem), the
 * roots (roots.pem) and the endpoint. The orders go in the order given, as a device that receives them one after the
 * other: an accepted one raises the SEQ kept, and one that waits stays pending.
 *
 *   order_check --keys DIR --host HOST --device B32 [--roots FILE] [--floor UNIX] [--expect REASON]
 *               [--active-key PEM] [--forge] ORDER.bin...
 *
 *   --roots       the roots the device carries (default DIR/roots.pem)
 *   --floor       the clock floor (default: now)
 *   --expect      the outcome of each order, separated by commas, the last one repeating: "ok" (default) or a
 *                 reason of devui_order_reason_name ("ok,seq": the first accepted, the second refused by its SEQ)
 *   --active-key  controls: the device carries this key as the active instead of DIR's
 *   --forge       controls: each order's first signature is made again by a key outside the three, over the same id
 *
 * Exit: 0 each order had the expected outcome; 1 some did not; 2 usage or a file that does not read. */

#include "devui/devui_conn.h"
#include "devui/devui_order.h"
#include "p256.h"

#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_ORDERS 16

static int fail_usage(const char *msg)
{
    fprintf(stderr, "order_check: %s\n", msg);
    return 2;
}

static int read_key(const char *path, uint8_t out[65])
{
    FILE *f = fopen(path, "rb");
    EVP_PKEY *k;
    size_t len = 0;
    int ok;
    if (f == NULL) {
        return -1;
    }
    k = PEM_read_PUBKEY(f, NULL, NULL, NULL);
    fclose(f);
    if (k == NULL) {
        ERR_clear_error();
        return -1;
    }
    ok = EVP_PKEY_get_octet_string_param(k, OSSL_PKEY_PARAM_ENCODED_PUBLIC_KEY, out, 65, &len) == 1 && len == 65 &&
         out[0] == 0x04u;
    EVP_PKEY_free(k);
    ERR_clear_error();
    return ok ? 0 : -1;
}

/* The SHA-256 of the DER of each certificate in the PEM file: the roots in use. Returns how many, -1 on error. */
static int read_roots(const char *path, uint8_t (*out)[32], int max)
{
    FILE *f = fopen(path, "rb");
    X509 *x;
    int n = 0;
    if (f == NULL) {
        return -1;
    }
    while ((x = PEM_read_X509(f, NULL, NULL, NULL)) != NULL) {
        unsigned char *der = NULL;
        int len = i2d_X509(x, &der);
        X509_free(x);
        if (len <= 0 || n == max || test_p256_sha256(NULL, der, (size_t)len, out[n]) != DEVUI_OK) {
            OPENSSL_free(der);
            fclose(f);
            return -1;
        }
        OPENSSL_free(der);
        n++;
    }
    ERR_clear_error();
    fclose(f);
    return n;
}

/* base32 of the device_id (D7): 26 characters; decoded and taken only if it encodes back to the same text */
static int read_device(const char *b32, uint8_t id[16])
{
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
    uint32_t acc = 0;
    unsigned bits = 0;
    size_t i, o = 0;
    char again[27];
    if (strlen(b32) != 26) {
        return -1;
    }
    for (i = 0; i < 26; i++) {
        const char *p = strchr(alphabet, b32[i]);
        if (p == NULL) {
            return -1;
        }
        acc = (acc << 5) | (uint32_t)(p - alphabet);
        bits += 5;
        if (bits >= 8) {
            if (o == 16) {
                return -1;
            }
            id[o++] = (uint8_t)(acc >> (bits - 8));
            bits -= 8;
            acc &= (1u << bits) - 1u;
        }
    }
    if (o != 16) {
        return -1;
    }
    devui_b32_device_id(id, again);
    again[26] = '\0';
    return strcmp(again, b32) == 0 ? 0 : -1;
}

static long read_file(const char *path, uint8_t *buf, size_t max)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (f == NULL) {
        return -1;
    }
    n = fread(buf, 1, max + 1, f);
    fclose(f);
    return n > max ? -1 : (long)n;
}

static void hex(const uint8_t *b, size_t n, char *out)
{
    size_t i;
    for (i = 0; i < n; i++) {
        sprintf(out + 2 * i, "%02x", b[i]);
    }
}

static const char *kind_name(uint8_t k)
{
    static const char *names[] = {"?", "move", "roots", "keys", "cancel", "life"};
    return k <= 5 ? names[k] : "?";
}

int main(int argc, char **argv)
{
    const char *keys_dir = NULL, *host = NULL, *device = NULL, *roots_path = NULL, *expect = "ok", *active = NULL;
    const char *orders[MAX_ORDERS];
    char path[1024], roots_default[1024], idhex[65];
    static const char *key_files[3] = {"order-active.pub.pem", "order-backup.pub.pem", "order-continuity.pub.pem"};
    static uint8_t keys[3][65], roots[DEVUI_ORDER_MAX_ROOTS][32], dev[16], obj[DEVUI_ORDER_MAX + 1];
    devui_crypto_t crypto;
    devui_order_state_t st;
    long long floor = (long long)time(NULL);
    int n_orders = 0, n_roots, i, forge = 0, misses = 0;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--forge") == 0) {
            forge = 1;
        } else if (strncmp(a, "--", 2) == 0) {
            if (v == NULL) {
                return fail_usage("falta o valor de uma opção");
            }
            if (strcmp(a, "--keys") == 0) {
                keys_dir = v;
            } else if (strcmp(a, "--host") == 0) {
                host = v;
            } else if (strcmp(a, "--device") == 0) {
                device = v;
            } else if (strcmp(a, "--roots") == 0) {
                roots_path = v;
            } else if (strcmp(a, "--floor") == 0) {
                floor = atoll(v);
            } else if (strcmp(a, "--expect") == 0) {
                expect = v;
            } else if (strcmp(a, "--active-key") == 0) {
                active = v;
            } else {
                return fail_usage("opção desconhecida");
            }
            i++;
        } else if (n_orders < MAX_ORDERS) {
            orders[n_orders++] = a;
        } else {
            return fail_usage("ordens demais");
        }
    }
    if (keys_dir == NULL || host == NULL || device == NULL || n_orders == 0) {
        return fail_usage("uso: order_check --keys DIR --host HOST --device B32 [--roots FILE] [--floor UNIX] "
                          "[--expect REASON] [--active-key PEM] [--forge] ORDER.bin...");
    }
    for (i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/%s", keys_dir, key_files[i]);
        if (read_key(i == 0 && active != NULL ? active : path, keys[i]) != 0) {
            fprintf(stderr, "order_check: chave que não lê: %s\n", i == 0 && active != NULL ? active : path);
            return 2;
        }
    }
    if (roots_path == NULL) {
        snprintf(roots_default, sizeof roots_default, "%s/roots.pem", keys_dir);
        roots_path = roots_default;
    }
    n_roots = read_roots(roots_path, roots, DEVUI_ORDER_MAX_ROOTS);
    if (n_roots <= 0) {
        fprintf(stderr, "order_check: raízes que não leem: %s\n", roots_path);
        return 2;
    }
    if (read_device(device, dev) != 0) {
        return fail_usage("device_id fora da forma (base32, 26 caracteres)");
    }

    memset(&crypto, 0, sizeof crypto);
    crypto.sha256 = test_p256_sha256;
    crypto.verify = test_p256_verify;
    memset(&st, 0, sizeof st);
    st.keys = (const uint8_t(*)[65])keys;
    st.device_id = dev;
    st.host = host;
    st.roots = (const uint8_t(*)[32])roots;
    st.n_roots = (size_t)n_roots;
    st.floor = (uint64_t)floor;
    printf("estado: host %s, %d raízes, device %s, piso %lld\n", host, n_roots, device, floor);

    for (i = 0; i < n_orders; i++) {
        devui_order_result_t res;
        const char *got;
        char want[32];
        size_t wl;
        long len = read_file(orders[i], obj, DEVUI_ORDER_MAX);
        if (len < 0) {
            fprintf(stderr, "order_check: ordem que não lê (ou maior que %u B): %s\n", DEVUI_ORDER_MAX, orders[i]);
            return 2;
        }
        if (forge) {
            /* the same object, its first signature made by a key outside the three over the same id */
            devui_order_t o;
            uint8_t d[32], pub[65], id[32];
            if (!devui_order_parse(&crypto, obj, (size_t)len, &o) ||
                test_p256_sha256(NULL, obj, o.signed_len, id) != DEVUI_OK ||
                test_p256_vector_key("fora das tres (order_check)", d, pub) != 0 ||
                test_p256_sign(d, id, (uint8_t *)o.sig[0]) != 0) {
                fprintf(stderr, "order_check: não deu para refazer a assinatura de %s\n", orders[i]);
                return 2;
            }
        }
        devui_order_check(&crypto, &st, obj, (size_t)len, &res);
        got = res.reason == DEVUI_ORDER_OK ? "ok" : devui_order_reason_name(res.reason);
        if (res.reason == DEVUI_ORDER_OK) {
            hex(res.id, 32, idhex);
            printf("%s: aceita, ordem %u (%s), %s, id %s\n", orders[i], (unsigned)res.order.seq,
                   kind_name(res.order.kind), res.now ? "vale já" : "espera os 7 dias", idhex);
            st.seq = res.order.seq;
            if (!res.now) {
                st.pending = true;
                memcpy(st.pending_id, res.id, 32);
                st.pending_signers = res.order.signers;
            }
        } else {
            printf("%s: recusada: %s\n", orders[i], got);
        }
        /* this order's expected outcome: the next item of --expect, or the last one again */
        wl = strcspn(expect, ",");
        snprintf(want, sizeof want, "%.*s", (int)wl, expect);
        if (expect[wl] == ',') {
            expect += wl + 1;
        }
        if (strcmp(got, want) != 0) {
            printf("  esperado: %s\n", want);
            misses++;
        }
    }
    return misses == 0 ? 0 : 1;
}
