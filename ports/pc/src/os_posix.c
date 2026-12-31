/* os.h on Linux. */
#define _GNU_SOURCE
#include "os.h"

#include <dirent.h>
#include <errno.h>
#include <openssl/ssl.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

void os_name(char *out, size_t size)
{
    struct utsname u;
    if (uname(&u) != 0) {
        snprintf(out, size, "Linux");
        return;
    }
    u.release[strcspn(u.release, "-+")] = '\0'; /* "6.8.0-49-generic": the distribution's part says nothing here */
    snprintf(out, size, "%.8s %.20s", u.sysname, u.release);
}

uint64_t os_mono_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) { /* it counts a machine's sleep too, as the cloud does */
        clock_gettime(CLOCK_MONOTONIC, &ts);
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

uint64_t os_unix_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void os_sleep_ms(uint32_t ms)
{
    struct timespec ts = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

struct os_thread {
    pthread_t t;
    void (*fn)(void *arg);
    void *arg;
};
struct os_mutex {
    pthread_mutex_t m;
};
struct os_cond {
    pthread_cond_t c;
};

static void *thread_main(void *p)
{
    os_thread_t *t = (os_thread_t *)p;
    t->fn(t->arg);
    return NULL;
}

static pthread_once_t once_ctl = PTHREAD_ONCE_INIT;
void os_once(void (*fn)(void))
{
    (void)pthread_once(&once_ctl, fn); /* one fn in the whole library */
}

static void *detached_main(void *p)
{
    os_thread_t t = *(os_thread_t *)p;
    free(p);
    t.fn(t.arg);
    return NULL;
}

/* The program's signals go to the program's threads; SIGPIPE blocked here, so a write to a closed connection is an error of
 * the write and never the end of the program, with its own handler untouched. */
static bool start(pthread_t *id, void *(*main_fn)(void *), void *arg)
{
    sigset_t all, old;
    int rc;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    rc = pthread_create(id, NULL, main_fn, arg);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    return rc == 0;
}

os_thread_t *os_thread_start(void (*fn)(void *arg), void *arg)
{
    os_thread_t *t = (os_thread_t *)malloc(sizeof *t);
    if (t == NULL) {
        return NULL;
    }
    t->fn = fn;
    t->arg = arg;
    if (!start(&t->t, thread_main, t)) {
        free(t);
        return NULL;
    }
    return t;
}

bool os_thread_detached(void (*fn)(void *arg), void *arg)
{
    os_thread_t *t = (os_thread_t *)malloc(sizeof *t);
    pthread_t id;
    if (t == NULL) {
        return false;
    }
    t->fn = fn;
    t->arg = arg;
    if (!start(&id, detached_main, t)) {
        free(t);
        return false;
    }
    (void)pthread_detach(id); /* t is the thread's */
    return true;
}

void os_thread_join(os_thread_t *t)
{
    if (t != NULL) {
        (void)pthread_join(t->t, NULL);
        free(t);
    }
}

uintptr_t os_thread_self(void)
{
    static __thread char here; /* its address: one per live thread */
    return (uintptr_t)&here;
}

os_mutex_t *os_mutex_new(void)
{
    os_mutex_t *m = (os_mutex_t *)malloc(sizeof *m);
    if (m != NULL && pthread_mutex_init(&m->m, NULL) != 0) {
        free(m);
        m = NULL;
    }
    return m;
}

void os_mutex_free(os_mutex_t *m)
{
    if (m != NULL) {
        (void)pthread_mutex_destroy(&m->m);
        free(m);
    }
}

void os_mutex_lock(os_mutex_t *m)
{
    (void)pthread_mutex_lock(&m->m);
}

void os_mutex_unlock(os_mutex_t *m)
{
    (void)pthread_mutex_unlock(&m->m);
}

os_cond_t *os_cond_new(void)
{
    os_cond_t *c = (os_cond_t *)malloc(sizeof *c);
    pthread_condattr_t a;
    if (c == NULL) {
        return NULL;
    }
    (void)pthread_condattr_init(&a);
    (void)pthread_condattr_setclock(&a, CLOCK_MONOTONIC); /* a clock set back never makes a wait longer */
    if (pthread_cond_init(&c->c, &a) != 0) {
        free(c);
        c = NULL;
    }
    (void)pthread_condattr_destroy(&a);
    return c;
}

void os_cond_free(os_cond_t *c)
{
    if (c != NULL) {
        (void)pthread_cond_destroy(&c->c);
        free(c);
    }
}

void os_cond_broadcast(os_cond_t *c)
{
    (void)pthread_cond_broadcast(&c->c);
}

bool os_cond_wait_ms(os_cond_t *c, os_mutex_t *m, uint32_t ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += (time_t)(ms / 1000u);
    ts.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_nsec -= 1000000000L;
        ts.tv_sec++;
    }
    return pthread_cond_timedwait(&c->c, &m->m, &ts) != ETIMEDOUT;
}

void os_flag_set(os_flag_t *f, bool on)
{
    __atomic_store_n(&f->v, on ? 1 : 0, __ATOMIC_SEQ_CST);
}

long os_count_add(os_count_t *c, long n)
{
    return __atomic_add_fetch(&c->v, n, __ATOMIC_SEQ_CST);
}

bool os_flag_get(const os_flag_t *f)
{
    return __atomic_load_n(&f->v, __ATOMIC_SEQ_CST) != 0;
}

/* --- sockets -------------------------------------------------------------------------------------------------------- */

bool os_net_init(void)
{
    return true;
}

void os_sock_close(os_sock_t s)
{
    if (s != OS_NO_SOCK) {
        (void)close((int)s);
    }
}

bool os_waker_open(os_waker_t *w)
{
    int p[2];
    if (pipe2(p, O_NONBLOCK | O_CLOEXEC) != 0) {
        w->rd = w->wr = OS_NO_SOCK;
        return false;
    }
    w->rd = p[0];
    w->wr = p[1];
    return true;
}

void os_waker_close(os_waker_t *w)
{
    os_sock_close(w->rd);
    os_sock_close(w->wr);
    w->rd = w->wr = OS_NO_SOCK;
}

void os_wake(const os_waker_t *w)
{
    ssize_t n;
    do {
        n = write((int)w->wr, "x", 1); /* a full pipe is awake already */
    } while (n < 0 && errno == EINTR);
}

void os_wake_clear(const os_waker_t *w)
{
    char b[64];
    ssize_t n;
    do {
        n = read((int)w->rd, b, sizeof b);
    } while (n > 0 || (n < 0 && errno == EINTR));
}

#define WAIT_MAX 32u

int os_wait(os_wait_t *w, size_t n, int ms)
{
    struct pollfd p[WAIT_MAX];
    size_t i;
    int rc;
    if (n > WAIT_MAX) {
        return -1;
    }
    for (i = 0; i < n; i++) {
        p[i].fd = (int)w[i].sock; /* poll skips a negative one */
        p[i].events = (short)(((w[i].want & OS_READ) != 0 ? POLLIN : 0) | ((w[i].want & OS_WRITE) != 0 ? POLLOUT : 0));
        p[i].revents = 0;
        w[i].got = 0;
    }
    rc = poll(p, (nfds_t)n, ms);
    if (rc < 0) {
        return errno == EINTR ? 0 : -1;
    }
    for (i = 0; i < n; i++) {
        if ((p[i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            w[i].got = w[i].want;
        } else {
            w[i].got = ((p[i].revents & POLLIN) != 0 ? OS_READ : 0u) | ((p[i].revents & POLLOUT) != 0 ? OS_WRITE : 0u);
        }
    }
    return rc;
}

/* What waits in the socket to be sent, at most. Left to itself Linux grows it to 4 MB and, once full, says "no room" until a third
 * of it has left: on a slow uplink, longer than the 10 s of a stalled send, with the connection moving (31/12/2026). */
#define NOTSENT 16384

static void sock_tune(int fd)
{
    int one = 1, idle = 60, every = 15, count = 4;
#ifdef TCP_NOTSENT_LOWAT
    int notsent = NOTSENT;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NOTSENT_LOWAT, &notsent, sizeof notsent);
#endif
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
}

os_sock_t os_tcp_connect(const char *host, uint16_t port, uint32_t timeout_ms, const os_waker_t *waker,
                         const os_flag_t *cancel)
{
    struct addrinfo hints, *res = NULL, *ai;
    uint64_t end = os_mono_ms() + timeout_ms;
    int left = 0, fd = -1;
    char ps[8];
    memset(&hints, 0, sizeof hints);
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%u", (unsigned)port);
    if (getaddrinfo(host, ps, &hints, &res) != 0) {
        return OS_NO_SOCK;
    }
    for (ai = res; ai != NULL; ai = ai->ai_next) {
        left++;
    }
    for (ai = res; ai != NULL && !os_flag_get(cancel); ai = ai->ai_next, left--) {
        uint64_t now = os_mono_ms(), mine = now < end ? now + (end - now) / (uint64_t)left : now;
        bool up = false;
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            up = true;
        } else if (errno == EINPROGRESS) {
            while (!up && !os_flag_get(cancel) && (now = os_mono_ms()) < mine) {
                os_wait_t w[2] = {{fd, OS_WRITE, 0}, {waker->rd, OS_READ, 0}};
                int err = 0;
                socklen_t el = sizeof err;
                if (os_wait(w, 2, (int)(mine - now)) < 0) {
                    break;
                }
                if (w[1].got != 0) {
                    os_wake_clear(waker);
                }
                if (w[0].got != 0) {
                    up = getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0;
                    break;
                }
            }
        }
        if (up) {
            sock_tune(fd);
            break;
        }
        (void)close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd < 0 ? OS_NO_SOCK : fd;
}

void os_sock_shut_send(os_sock_t s)
{
    (void)shutdown((int)s, SHUT_WR);
}

int os_sock_drain(os_sock_t s)
{
    char b[4096];
    ssize_t n = recv((int)s, b, sizeof b, 0);
    return n > 0 ? 1 : n == 0 ? 0 : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? -1 : 0;
}

int os_sock_recv(os_sock_t s, void *buf, size_t n)
{
    ssize_t r = recv((int)s, buf, n, 0);
    return r > 0 ? (int)r : r == 0 ? 0 : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? -1 : 0;
}

int os_sock_send(os_sock_t s, const void *buf, size_t n)
{
    ssize_t r = send((int)s, buf, n > 1u << 20 ? 1u << 20 : n, MSG_NOSIGNAL);
    return r > 0 ? (int)r : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? -1 : 0;
}

#define SOCK int
#define BAD_SOCK (-1)
#define NEW_SOCK(f) socket((f), SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)
#define REUSE SO_REUSEADDR /* the port of a program that just ended */
#define ADDRLEN socklen_t
#define NOT_MINE (errno == EADDRNOTAVAIL)
int os_listen(const char *address, uint16_t port, os_sock_t out[2], size_t *n)
{
    static const char *const ALL[2] = {"0.0.0.0", "::"};
    size_t i, many = address == NULL ? 2u : 1u;
    int rc = OS_ERR;
    char ps[8];
    snprintf(ps, sizeof ps, "%u", (unsigned)port);
    *n = 0;
    for (i = 0; i < many; i++) {
        struct addrinfo hints, *res = NULL;
        SOCK s;
        int on = 1;
        memset(&hints, 0, sizeof hints);
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_NUMERICHOST | AI_PASSIVE;
        if (getaddrinfo(address != NULL ? address : ALL[i], ps, &hints, &res) != 0) {
            return *n > 0 ? OS_OK : OS_NOT_FOUND;
        }
        s = NEW_SOCK(res->ai_family);
        if (s != BAD_SOCK) {
            (void)setsockopt(s, SOL_SOCKET, REUSE, (const char *)&on, sizeof on);
            if (res->ai_family == AF_INET6) {
                (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&on, sizeof on);
            }
            if (bind(s, res->ai_addr, (ADDRLEN)res->ai_addrlen) == 0 && listen(s, 16) == 0) {
                out[(*n)++] = (os_sock_t)s;
                rc = OS_OK;
            } else {
                if (i == 0 || *n == 0) {
                    rc = NOT_MINE ? OS_NOT_FOUND : OS_ERR;
                }
                os_sock_close((os_sock_t)s);
                if (i == 0 && address == NULL) { /* the IPv4 is the one people write: without it there is no page */
                    freeaddrinfo(res);
                    return OS_ERR;
                }
            }
        }
        freeaddrinfo(res);
    }
    return rc;
}

os_sock_t os_accept(os_sock_t lis)
{
    int s = accept4((int)lis, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC), one = 1;
    if (s < 0) {
        return OS_NO_SOCK;
    }
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    return s;
}

/* By the distributions' own places: an OpenSSL linked into the library has the ones of whoever built it. */
bool os_system_roots(struct ssl_ctx_st *ctx)
{
    static const char *const FILES[] = {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                                        "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem"};
    size_t i;
    const char *own = getenv("SSL_CERT_FILE");
    if (own != NULL && own[0] != '\0') {
        return SSL_CTX_load_verify_locations(ctx, own, NULL) == 1;
    }
    for (i = 0; i < sizeof FILES / sizeof *FILES; i++) {
        if (SSL_CTX_load_verify_locations(ctx, FILES[i], NULL) == 1) {
            return true;
        }
    }
    return false;
}

/* --- files ---------------------------------------------------------------------------------------------------------- */

char *os_full_path(const char *path)
{
    size_t n = strlen(path), cap = 256;
    char *b = NULL, *whole;
    if (path[0] == '/') {
        return strdup(path);
    }
    for (;; cap *= 2u) {
        char *more = (char *)realloc(b, cap + n + 2u);
        if (more == NULL) {
            free(b);
            return NULL;
        }
        b = more;
        if (getcwd(b, cap) != NULL) {
            break;
        }
        if (errno != ERANGE) {
            free(b);
            return NULL;
        }
    }
    whole = b + strlen(b);
    *whole = '/';
    memcpy(whole + 1, path, n + 1u);
    return b;
}

int os_mkdirs(const char *path)
{
    size_t n = strlen(path), i;
    char *p;
    struct stat st;
    if (n == 0 || (p = (char *)malloc(n + 1)) == NULL) {
        return OS_ERR;
    }
    memcpy(p, path, n + 1);
    for (i = 1; i <= n; i++) {
        if (p[i] == '/' || p[i] == '\0') {
            char c = p[i];
            p[i] = '\0';
            if (mkdir(p, 0700) != 0 && errno != EEXIST && stat(p, &st) != 0) {
                free(p);
                return OS_ERR;
            }
            p[i] = c;
        }
    }
    free(p);
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode) ? OS_OK : OS_ERR;
}

int os_read_file(const char *path, uint8_t **data, size_t *len, size_t max)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    uint8_t *b;
    size_t got = 0;
    if (fd < 0) {
        return errno == ENOENT ? OS_NOT_FOUND : OS_ERR;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > max ||
        (b = (uint8_t *)malloc((size_t)st.st_size + 1u)) == NULL) {
        (void)close(fd);
        return OS_ERR;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
        if (r < 0 && errno == EINTR) {
            continue;
        }
        if (r <= 0) {
            break;
        }
        got += (size_t)r;
    }
    (void)close(fd);
    if (got != (size_t)st.st_size) {
        free(b);
        return OS_ERR;
    }
    *data = b;
    *len = got;
    return OS_OK;
}

/* The name's place in the folder reaches the disk too: without it a power cut may bring the old file back, or none. */
static int sync_parent(const char *path)
{
    const char *s = strrchr(path, '/');
    size_t n = s == NULL ? 1u : s == path ? 1u : (size_t)(s - path);
    char *d = (char *)malloc(n + 1);
    int fd, rc;
    if (d == NULL) {
        return OS_ERR;
    }
    memcpy(d, s == NULL ? "." : path, n);
    d[n] = '\0';
    fd = open(d, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    free(d);
    if (fd < 0) {
        return OS_ERR;
    }
    rc = fsync(fd) == 0 || errno == EINVAL ? OS_OK : OS_ERR; /* EINVAL: a file system with no such thing */
    (void)close(fd);
    return rc;
}

int os_write_file(const char *path, const void *data, size_t len)
{
    size_t n = strlen(path), done = 0;
    char *tmp = (char *)malloc(n + 5);
    int fd, rc = OS_ERR;
    if (tmp == NULL) {
        return OS_ERR;
    }
    memcpy(tmp, path, n);
    memcpy(tmp + n, ".tmp", 5);
    (void)unlink(tmp); /* one a cut left behind, whatever its permission */
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0) {
        while (done < len) {
            ssize_t w = write(fd, (const uint8_t *)data + done, len - done);
            if (w < 0 && errno == EINTR) {
                continue;
            }
            if (w <= 0) {
                break;
            }
            done += (size_t)w;
        }
        rc = done == len && fsync(fd) == 0 ? OS_OK : OS_ERR;
        if (close(fd) != 0) {
            rc = OS_ERR;
        }
        if (rc == OS_OK && rename(tmp, path) != 0) {
            rc = OS_ERR;
        }
        if (rc == OS_OK) {
            rc = sync_parent(path);
        } else {
            (void)unlink(tmp);
        }
    }
    free(tmp);
    return rc;
}

int os_remove_file(const char *path)
{
    if (unlink(path) != 0) {
        return errno == ENOENT ? OS_OK : OS_ERR;
    }
    return sync_parent(path);
}

int os_list_dir(const char *path, void (*fn)(void *ctx, const char *name), void *ctx)
{
    DIR *d = opendir(path);
    struct dirent *e;
    if (d == NULL) {
        return OS_ERR;
    }
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] != '.') {
            fn(ctx, e->d_name);
        }
    }
    (void)closedir(d);
    return OS_OK;
}

struct os_lock {
    int fd, dir;
};

int os_lock_file(const char *path, os_lock_t **out)
{
    os_lock_t *l = (os_lock_t *)malloc(sizeof *l);
    int rc;
    const char *slash = strrchr(path, '/');
    char *d = slash != NULL && slash != path ? strndup(path, (size_t)(slash - path)) : NULL;
    if (l == NULL) {
        free(d);
        return OS_ERR;
    }
    l->dir = d != NULL ? open(d, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    free(d);
    if (l->dir >= 0 && flock(l->dir, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) { /* another error: only the file, then */
        (void)close(l->dir);
        free(l);
        return OS_IN_USE;
    }
    l->fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (l->fd < 0) {
        if (l->dir >= 0) {
            (void)close(l->dir);
        }
        free(l);
        return OS_ERR;
    }
    if (flock(l->fd, LOCK_EX | LOCK_NB) != 0) { /* the system lets it go when the program ends, however it ends */
        rc = errno == EWOULDBLOCK ? OS_IN_USE : OS_ERR;
        if (l->dir >= 0) {
            (void)close(l->dir);
        }
        (void)close(l->fd);
        free(l);
        return rc;
    }
    *out = l;
    return OS_OK;
}

void os_unlock_file(os_lock_t *l)
{
    if (l != NULL) {
        if (l->dir >= 0) {
            (void)close(l->dir);
        }
        (void)close(l->fd);
        free(l);
    }
}

int os_protect(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len)
{
    *out = (uint8_t *)malloc(len > 0 ? len : 1);
    if (*out == NULL) {
        return OS_ERR;
    }
    memcpy(*out, in, len);
    *out_len = len;
    return OS_OK;
}

int os_unprotect(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len)
{
    return os_protect(in, len, out, out_len);
}

bool os_others_can_read(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & 077) != 0;
}
