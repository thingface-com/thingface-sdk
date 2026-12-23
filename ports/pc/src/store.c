#include "store.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <stdlib.h>
#include <string.h>

/* "TFD1", kind (0 plain, 1 secret), 3 zeros, the SHA-256 of what follows the head, and it. */
#define HEAD 40u
static const uint8_t MAGIC[4] = {'T', 'F', 'D', '1'};

struct store {
    os_lock_t *lock;
    size_t dir_len;
    char path[1]; /* the folder, a '/', and room for a key and ".bin" */
};

static bool sha(const uint8_t *p, size_t n, uint8_t out[32])
{
    unsigned int l = 0;
    return EVP_Digest(p, n, out, &l, EVP_sha256(), NULL) == 1 && l == 32u;
}

/* The path of a key, in s->path; NULL when the key is out of its form. */
static const char *path_of(store_t *s, const char *key)
{
    size_t n = strlen(key), i;
    if (n == 0 || n > 40 || key[0] == '.') {
        return NULL;
    }
    for (i = 0; i < n; i++) {
        char c = key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
            return NULL;
        }
    }
    memcpy(s->path + s->dir_len, key, n);
    memcpy(s->path + s->dir_len + n, ".bin", 5);
    return s->path;
}

int store_open(const char *dir, store_t **out)
{
    size_t n = strlen(dir);
    store_t *s;
    int rc;
    if (n == 0 || os_mkdirs(dir) != OS_OK || (s = (store_t *)calloc(1, sizeof *s + n + 1 + 40 + 5)) == NULL) {
        return STORE_ERR;
    }
    memcpy(s->path, dir, n);
    s->path[n] = '/';
    s->dir_len = n + 1;
    memcpy(s->path + s->dir_len, "lock", 5);
    rc = os_lock_file(s->path, &s->lock);
    if (rc != OS_OK) {
        free(s);
        return rc == OS_IN_USE ? STORE_IN_USE : STORE_ERR;
    }
    *out = s;
    return STORE_OK;
}

void store_close(store_t *s)
{
    if (s != NULL) {
        os_unlock_file(s->lock);
        free(s);
    }
}

int store_get(store_t *s, const char *key, void *buf, size_t *len, bool secret)
{
    const char *p = path_of(s, key);
    uint8_t *raw = NULL, *open = NULL, h[32];
    size_t n = 0, on = 0;
    int rc = p == NULL ? OS_ERR : os_read_file(p, &raw, &n, STORE_VALUE_MAX + HEAD + 4096u);
    if (rc != OS_OK) {
        return rc == OS_NOT_FOUND ? STORE_NOT_FOUND : STORE_ERR;
    }
    rc = STORE_DAMAGED;
    if (n >= HEAD && memcmp(raw, MAGIC, 4) == 0 && raw[4] == (secret ? 1 : 0) && sha(raw + HEAD, n - HEAD, h) &&
        memcmp(h, raw + 8, 32) == 0) {
        const uint8_t *v = raw + HEAD;
        size_t vn = n - HEAD;
        if (secret && os_unprotect(v, vn, &open, &on) == OS_OK) {
            v = open;
            vn = on;
        }
        if (!secret || open != NULL) {
            if (vn <= *len) {
                memcpy(buf, v, vn);
                *len = vn;
                rc = STORE_OK;
            } else {
                rc = STORE_ERR;
            }
        }
    }
    if (open != NULL) {
        OPENSSL_cleanse(open, on);
        free(open);
    }
    OPENSSL_cleanse(raw, n);
    free(raw);
    return rc;
}

int store_put(store_t *s, const char *key, const void *data, size_t len, bool secret)
{
    const char *p = path_of(s, key);
    uint8_t *shut = NULL, *raw;
    const uint8_t *v = (const uint8_t *)data;
    size_t vn = len, sn = 0;
    int rc = STORE_ERR;
    if (p == NULL || len > STORE_VALUE_MAX) {
        return STORE_ERR;
    }
    if (secret) {
        if (os_protect(v, len, &shut, &sn) != OS_OK) {
            return STORE_ERR;
        }
        v = shut;
        vn = sn;
    }
    raw = (uint8_t *)calloc(1, HEAD + vn);
    if (raw != NULL) {
        memcpy(raw, MAGIC, 4);
        raw[4] = secret ? 1 : 0;
        if (vn > 0) {
            memcpy(raw + HEAD, v, vn);
        }
        if (sha(raw + HEAD, vn, raw + 8) && os_write_file(p, raw, HEAD + vn) == OS_OK) {
            rc = STORE_OK;
        }
        OPENSSL_cleanse(raw, HEAD + vn);
        free(raw);
    }
    if (shut != NULL) {
        OPENSSL_cleanse(shut, sn);
        free(shut);
    }
    return rc;
}

int store_del(store_t *s, const char *key)
{
    const char *p = path_of(s, key);
    return p != NULL && os_remove_file(p) == OS_OK ? STORE_OK : STORE_ERR;
}

bool store_readable(store_t *s, const char *key)
{
    const char *p = path_of(s, key);
    uint8_t *raw = NULL;
    size_t n = 0;
    int rc = p == NULL ? OS_ERR : os_read_file(p, &raw, &n, STORE_VALUE_MAX + HEAD + 4096u);
    if (rc == OS_OK) {
        OPENSSL_cleanse(raw, n);
        free(raw);
    }
    return rc == OS_OK || rc == OS_NOT_FOUND;
}

bool store_exposed(store_t *s, const char *key)
{
    const char *p = path_of(s, key);
    return p != NULL && os_others_can_read(p);
}
