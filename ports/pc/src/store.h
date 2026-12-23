#ifndef DEVUI_PC_STORE_H
#define DEVUI_PC_STORE_H

/* The data folder: one small file per value, each written whole or not at all, with its SHA-256; a lock so only one
 * program has it. A value damaged is told apart from one that never was: the identity is never made again over it. */

#include "os.h"

#define STORE_OK 0
#define STORE_ERR (-1) /* the system did not do it: the disk, the permission; or the room given is too small */
#define STORE_NOT_FOUND (-2)
#define STORE_IN_USE (-3)
#define STORE_DAMAGED (-4) /* it is there and is not what was written: a damaged file, or one of another user (DPAPI) */
#define STORE_VALUE_MAX 65536u

typedef struct store store_t;
int store_open(const char *dir, store_t **out);
void store_close(store_t *s);
/* key: 1 to 40 of a-z, 0-9, '.', '_' and '-', not starting with '.'. *len: the room of buf, then the value's size. */
int store_get(store_t *s, const char *key, void *buf, size_t *len, bool secret);
int store_put(store_t *s, const char *key, const void *data, size_t len, bool secret);
int store_del(store_t *s, const char *key);
bool store_readable(store_t *s, const char *key); /* false: it is there, or may be, and the system does not give it now */
bool store_exposed(store_t *s, const char *key); /* others can read the file */

#endif /* DEVUI_PC_STORE_H */
