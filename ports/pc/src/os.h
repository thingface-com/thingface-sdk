#ifndef DEVUI_PC_OS_H
#define DEVUI_PC_OS_H

/* What the SDK needs of the operating system, once for each: os_posix.c (Linux) and os_win.c (Windows). Nothing here
 * knows the protocol. The paths and the names are UTF-8 on both. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The system's name and version, for the portal: "Linux 6.8.0", "Windows 10.0.26300". */
void os_name(char *out, size_t size);

/* --- time ----------------------------------------------------------------------------------------------------------- */
uint64_t os_mono_ms(void); /* never goes back */
uint64_t os_unix_ms(void);
void os_sleep_ms(uint32_t ms);

/* --- threads -------------------------------------------------------------------------------------------------------- */
typedef struct os_thread os_thread_t;
typedef struct os_mutex os_mutex_t;
typedef struct os_cond os_cond_t;
os_thread_t *os_thread_start(void (*fn)(void *arg), void *arg); /* NULL: not started */
void os_thread_join(os_thread_t *t);                            /* waits for its end and frees it */
/* One that frees itself at its end; nobody joins it. */
bool os_thread_detached(void (*fn)(void *arg), void *arg);
uintptr_t os_thread_self(void);                                 /* never 0, one per live thread */
os_mutex_t *os_mutex_new(void);
void os_mutex_free(os_mutex_t *m);
void os_mutex_lock(os_mutex_t *m);
void os_mutex_unlock(os_mutex_t *m);
os_cond_t *os_cond_new(void);
void os_cond_free(os_cond_t *c);
void os_cond_broadcast(os_cond_t *c);
bool os_cond_wait_ms(os_cond_t *c, os_mutex_t *m, uint32_t ms); /* false: the time passed (it may also wake for nothing) */

/* Runs fn once in the life of the process, whatever the threads that ask. */
void os_once(void (*fn)(void));
/* A flag one thread sets and another reads. */
typedef struct {
    long v;
} os_flag_t;
void os_flag_set(os_flag_t *f, bool on);
bool os_flag_get(const os_flag_t *f);
/* A count several threads change; the value after it. */
typedef struct {
    long v;
} os_count_t;
long os_count_add(os_count_t *c, long n);

/* --- sockets -------------------------------------------------------------------------------------------------------- */
typedef intptr_t os_sock_t;
#define OS_NO_SOCK ((os_sock_t)-1)
#define OS_READ 1u
#define OS_WRITE 2u
bool os_net_init(void);
void os_sock_close(os_sock_t s);
/* A socket that os_wake makes readable, to end a wait from another thread; os_wake_clear drains it. */
typedef struct {
    os_sock_t rd, wr;
} os_waker_t;
bool os_waker_open(os_waker_t *w);
void os_waker_close(os_waker_t *w);
void os_wake(const os_waker_t *w);
void os_wake_clear(const os_waker_t *w);
typedef struct {
    os_sock_t sock; /* OS_NO_SOCK: skipped */
    unsigned want;  /* OS_READ, OS_WRITE */
    unsigned got;   /* filled; an error or the end of the connection comes as what was wanted */
} os_wait_t;
/* Waits for one of them, ms at most. How many are ready, 0 when the time passed, below 0 on an error. */
int os_wait(os_wait_t *w, size_t n, int ms);
/* A TCP connection to host:port, each of its addresses in turn, timeout_ms in all; non-blocking, with TCP_NODELAY and
 * the keepalive on. cancel, once set, ends it (looked at whenever waker wakes). OS_NO_SOCK: none. */
os_sock_t os_tcp_connect(const char *host, uint16_t port, uint32_t timeout_ms, const os_waker_t *waker,
                         const os_flag_t *cancel);

void os_sock_shut_send(os_sock_t s); /* our side of the connection ends; the other's may still come */
int os_sock_drain(os_sock_t s);      /* reads and throws away: above 0 something came, 0 it ended, below 0 nothing now */

/* Bytes there and now, on a non-blocking socket: above 0 how many, 0 it ended, below 0 nothing now. */
int os_sock_recv(os_sock_t s, void *buf, size_t n);
int os_sock_send(os_sock_t s, const void *buf, size_t n);
/* Listens on an address of this machine (an IP; NULL: every one, IPv4 and IPv6). OS_NOT_FOUND: not one of this machine;
 * OS_ERR: the port is taken or not allowed. */
int os_listen(const char *address, uint16_t port, os_sock_t out[2], size_t *n);
os_sock_t os_accept(os_sock_t lis); /* non-blocking; OS_NO_SOCK: none */

/* The system's trust, into an OpenSSL SSL_CTX (SSL_CERT_FILE names other roots): false when there is none. On Windows it is
 * the system that checks the chain and the name (SSL_set_tlsext_host_name's): it brings the roots it does not have yet. */
struct ssl_ctx_st;
bool os_system_roots(struct ssl_ctx_st *ctx);

/* --- files ---------------------------------------------------------------------------------------------------------- */
#define OS_OK 0
#define OS_ERR (-1)
#define OS_NOT_FOUND (-2)
#define OS_IN_USE (-3)
/* The path from the root, so a later change of the program's folder does not move it; malloc'ed, NULL when it is none. */
char *os_full_path(const char *path);
int os_mkdirs(const char *path);                              /* and its parents; private to the user the one it makes */
int os_read_file(const char *path, uint8_t **data, size_t *len, size_t max); /* malloc'ed */
/* The whole file or none: a temporary beside it, flushed to the disk, takes its place. Readable by its user only. */
int os_write_file(const char *path, const void *data, size_t len);
int os_remove_file(const char *path); /* OS_OK too when it is not there */
/* Each regular file of the folder, by its name; fn may remove it. */
int os_list_dir(const char *path, void (*fn)(void *ctx, const char *name), void *ctx);
typedef struct os_lock os_lock_t;
/* OS_IN_USE: another holds it, of this program or of another. On Linux the file's folder is held too, so removing the file
 * lets nobody in. */
int os_lock_file(const char *path, os_lock_t **out);
void os_unlock_file(os_lock_t *l);
/* A secret at rest: enciphered for the user of the program by DPAPI on Windows; as it is on Linux, where the file's
 * permission keeps it. malloc'ed. */
int os_protect(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len);
int os_unprotect(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len);
bool os_others_can_read(const char *path); /* Linux: the permission lets someone else read it */

#endif /* DEVUI_PC_OS_H */
