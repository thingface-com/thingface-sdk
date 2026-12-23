/* os.h on Windows (10 and later). */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include "os.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <dpapi.h>
#include <process.h>
#include <sddl.h>
#include <wincrypt.h>

#undef X509_NAME
#undef X509_EXTENSIONS
#include <openssl/ssl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void os_name(char *out, size_t size)
{
    /* the version the manifest does not change (GetVersionEx lies to a program with none) */
    typedef LONG(WINAPI * rtl_get_version_t)(OSVERSIONINFOW *);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    rtl_get_version_t f = nt != NULL ? (rtl_get_version_t)(void (*)(void))GetProcAddress(nt, "RtlGetVersion") : NULL;
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    if (f == NULL || f(&v) != 0) {
        snprintf(out, size, "Windows");
        return;
    }
    snprintf(out, size, "Windows %lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
}

uint64_t os_mono_ms(void)
{
    return GetTickCount64();
}

uint64_t os_unix_ms(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimePreciseAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart / 10000u - 11644473600000u;
}

void os_sleep_ms(uint32_t ms)
{
    Sleep(ms);
}

struct os_thread {
    HANDLE h;
    void (*fn)(void *arg);
    void *arg;
};
struct os_mutex {
    SRWLOCK l;
};
struct os_cond {
    CONDITION_VARIABLE c;
};

static unsigned __stdcall thread_main(void *p)
{
    os_thread_t *t = (os_thread_t *)p;
    t->fn(t->arg);
    return 0;
}

static BOOL CALLBACK once_main(PINIT_ONCE o, PVOID p, PVOID *c)
{
    (void)o;
    (void)c;
    (*(void (**)(void))p)();
    return TRUE;
}

void os_once(void (*fn)(void))
{
    static INIT_ONCE ctl = INIT_ONCE_STATIC_INIT; /* one fn in the whole library */
    (void)InitOnceExecuteOnce(&ctl, once_main, (PVOID)&fn, NULL);
}

os_thread_t *os_thread_start(void (*fn)(void *arg), void *arg)
{
    os_thread_t *t = (os_thread_t *)malloc(sizeof *t);
    if (t == NULL) {
        return NULL;
    }
    t->fn = fn;
    t->arg = arg;
    t->h = (HANDLE)_beginthreadex(NULL, 0, thread_main, t, 0, NULL);
    if (t->h == NULL) {
        free(t);
        return NULL;
    }
    return t;
}

static unsigned __stdcall detached_main(void *p)
{
    os_thread_t t = *(os_thread_t *)p;
    free(p);
    t.fn(t.arg);
    return 0;
}

bool os_thread_detached(void (*fn)(void *arg), void *arg)
{
    HANDLE h;
    os_thread_t *t = (os_thread_t *)malloc(sizeof *t);
    if (t == NULL) {
        return false;
    }
    t->fn = fn;
    t->arg = arg;
    h = (HANDLE)_beginthreadex(NULL, 0, detached_main, t, 0, NULL); /* t is the thread's from here on */
    if (h == NULL) {
        free(t);
        return false;
    }
    CloseHandle(h);
    return true;
}

void os_thread_join(os_thread_t *t)
{
    if (t != NULL) {
        (void)WaitForSingleObject(t->h, INFINITE);
        CloseHandle(t->h);
        free(t);
    }
}

uintptr_t os_thread_self(void)
{
    return (uintptr_t)GetCurrentThreadId();
}

os_mutex_t *os_mutex_new(void)
{
    os_mutex_t *m = (os_mutex_t *)malloc(sizeof *m);
    if (m != NULL) {
        InitializeSRWLock(&m->l);
    }
    return m;
}

void os_mutex_free(os_mutex_t *m)
{
    free(m);
}

void os_mutex_lock(os_mutex_t *m)
{
    AcquireSRWLockExclusive(&m->l);
}

void os_mutex_unlock(os_mutex_t *m)
{
    ReleaseSRWLockExclusive(&m->l);
}

os_cond_t *os_cond_new(void)
{
    os_cond_t *c = (os_cond_t *)malloc(sizeof *c);
    if (c != NULL) {
        InitializeConditionVariable(&c->c);
    }
    return c;
}

void os_cond_free(os_cond_t *c)
{
    free(c);
}

void os_cond_broadcast(os_cond_t *c)
{
    WakeAllConditionVariable(&c->c);
}

bool os_cond_wait_ms(os_cond_t *c, os_mutex_t *m, uint32_t ms)
{
    return SleepConditionVariableSRW(&c->c, &m->l, ms, 0) != 0;
}

void os_flag_set(os_flag_t *f, bool on)
{
    (void)InterlockedExchange((volatile LONG *)&f->v, on ? 1 : 0);
}

long os_count_add(os_count_t *c, long n)
{
    return InterlockedExchangeAdd((volatile LONG *)&c->v, n) + n;
}

bool os_flag_get(const os_flag_t *f)
{
    return ReadAcquire((const volatile LONG *)&f->v) != 0; /* never a write: the flag may be a constant */
}

/* --- sockets -------------------------------------------------------------------------------------------------------- */

bool os_net_init(void)
{
    WSADATA d;
    return WSAStartup(MAKEWORD(2, 2), &d) == 0; /* counted by the system; never undone: the program may use sockets too */
}

void os_sock_close(os_sock_t s)
{
    if (s != OS_NO_SOCK) {
        (void)closesocket((SOCKET)s);
    }
}

/* A UDP socket of the loopback connected to itself: WSAPoll waits for sockets only. */
bool os_waker_open(os_waker_t *w)
{
    /* overlapped: without it Windows runs one call at a time on the socket, and the send waits for the poll to end */
    SOCKET s = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    struct sockaddr_in a;
    int al = sizeof a;
    u_long on = 1;
    w->rd = w->wr = OS_NO_SOCK;
    if (s == INVALID_SOCKET) {
        return false;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || getsockname(s, (struct sockaddr *)&a, &al) != 0 ||
        connect(s, (struct sockaddr *)&a, sizeof a) != 0 || ioctlsocket(s, FIONBIO, &on) != 0) {
        (void)closesocket(s);
        return false;
    }
    w->rd = w->wr = (os_sock_t)s;
    return true;
}

void os_waker_close(os_waker_t *w)
{
    os_sock_close(w->rd);
    w->rd = w->wr = OS_NO_SOCK;
}

void os_wake(const os_waker_t *w)
{
    (void)send((SOCKET)w->wr, "x", 1, 0); /* a full buffer is awake already */
}

void os_wake_clear(const os_waker_t *w)
{
    char b[8];
    while (recv((SOCKET)w->rd, b, sizeof b, 0) > 0) {
    }
}

#define WAIT_MAX 32u

int os_wait(os_wait_t *w, size_t n, int ms)
{
    WSAPOLLFD p[WAIT_MAX];
    size_t at[WAIT_MAX], i;
    ULONG k = 0;
    int rc;
    if (n > WAIT_MAX) {
        return -1;
    }
    for (i = 0; i < n; i++) {
        w[i].got = 0;
        if (w[i].sock != OS_NO_SOCK) {
            p[k].fd = (SOCKET)w[i].sock;
            p[k].events = (SHORT)(((w[i].want & OS_READ) != 0 ? POLLRDNORM : 0) |
                                  ((w[i].want & OS_WRITE) != 0 ? POLLWRNORM : 0));
            p[k].revents = 0;
            at[k++] = i;
        }
    }
    if (k == 0) {
        Sleep(ms < 0 ? INFINITE : (DWORD)ms);
        return 0;
    }
    rc = WSAPoll(p, k, ms);
    if (rc < 0) {
        return -1;
    }
    for (i = 0; i < k; i++) {
        os_wait_t *o = &w[at[i]];
        if ((p[i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            o->got = o->want;
        } else {
            o->got = ((p[i].revents & POLLRDNORM) != 0 ? OS_READ : 0u) | ((p[i].revents & POLLWRNORM) != 0 ? OS_WRITE : 0u);
        }
    }
    return rc;
}

static void sock_tune(SOCKET s)
{
    BOOL one = TRUE;
    struct tcp_keepalive ka = {1, 60000, 15000};
    DWORD got = 0;
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    (void)WSAIoctl(s, SIO_KEEPALIVE_VALS, &ka, sizeof ka, NULL, 0, &got, NULL, NULL);
}

os_sock_t os_tcp_connect(const char *host, uint16_t port, uint32_t timeout_ms, const os_waker_t *waker,
                         const os_flag_t *cancel)
{
    struct addrinfo hints, *res = NULL, *ai;
    uint64_t end = os_mono_ms() + timeout_ms;
    int left = 0;
    SOCKET s = INVALID_SOCKET;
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
        u_long on = 1;
        bool up = false;
        s = WSASocketW(ai->ai_family, ai->ai_socktype, ai->ai_protocol, NULL, 0,
                       WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
        if (s == INVALID_SOCKET) {
            continue;
        }
        if (ioctlsocket(s, FIONBIO, &on) == 0) {
            if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0) {
                up = true;
            } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
                while (!up && !os_flag_get(cancel) && (now = os_mono_ms()) < mine) {
                    os_wait_t w[2] = {{0, OS_WRITE, 0}, {0, OS_READ, 0}};
                    int err = 0, el = sizeof err;
                    w[0].sock = (os_sock_t)s;
                    w[1].sock = waker->rd;
                    if (os_wait(w, 2, (int)(mine - now)) < 0) {
                        break;
                    }
                    if (w[1].got != 0) {
                        os_wake_clear(waker);
                    }
                    if (w[0].got != 0) {
                        up = getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &el) == 0 && err == 0;
                        break;
                    }
                }
            }
        }
        if (up) {
            sock_tune(s);
            break;
        }
        (void)closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return s == INVALID_SOCKET ? OS_NO_SOCK : (os_sock_t)s;
}

void os_sock_shut_send(os_sock_t s)
{
    (void)shutdown((SOCKET)s, SD_SEND);
}

int os_sock_drain(os_sock_t s)
{
    char b[4096];
    int n = recv((SOCKET)s, b, sizeof b, 0);
    return n > 0 ? 1 : n == 0 ? 0 : WSAGetLastError() == WSAEWOULDBLOCK ? -1 : 0;
}

int os_sock_recv(os_sock_t s, void *buf, size_t n)
{
    int r = recv((SOCKET)s, (char *)buf, (int)(n > 1u << 20 ? 1u << 20 : n), 0);
    return r > 0 ? r : r == 0 ? 0 : WSAGetLastError() == WSAEWOULDBLOCK ? -1 : 0;
}

int os_sock_send(os_sock_t s, const void *buf, size_t n)
{
    int r = send((SOCKET)s, (const char *)buf, (int)(n > 1u << 20 ? 1u << 20 : n), 0);
    return r > 0 ? r : WSAGetLastError() == WSAEWOULDBLOCK ? -1 : 0;
}

static SOCKET listen_sock(int family)
{
    SOCKET s = WSASocketW(family, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    u_long on = 1;
    if (s != INVALID_SOCKET) {
        (void)ioctlsocket(s, FIONBIO, &on);
    }
    return s;
}

#define SOCK SOCKET
#define BAD_SOCK INVALID_SOCKET
#define NEW_SOCK(f) listen_sock(f)
#define REUSE SO_EXCLUSIVEADDRUSE /* on Windows SO_REUSEADDR lets another program take the port of a living one */
#define ADDRLEN int
#define NOT_MINE (WSAGetLastError() == WSAEADDRNOTAVAIL)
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
    SOCKET s = accept((SOCKET)lis, NULL, NULL);
    BOOL one = TRUE;
    u_long on = 1;
    if (s == INVALID_SOCKET) {
        return OS_NO_SOCK;
    }
    (void)SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    (void)ioctlsocket(s, FIONBIO, &on);
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    return (os_sock_t)s;
}

/* The server's certificate by the system's own rules: its roots (which Windows brings as they are asked for, so a fresh one
 * has few), what each is good for, the dates and the name. */
static int by_system(X509_STORE_CTX *x, void *arg)
{
    const SSL *ssl = (const SSL *)X509_STORE_CTX_get_ex_data(x, SSL_get_ex_data_X509_STORE_CTX_idx());
    const char *name = ssl != NULL ? SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name) : NULL;
    STACK_OF(X509) *more = X509_STORE_CTX_get0_untrusted(x);
    HCERTSTORE st = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    PCCERT_CONTEXT leaf = NULL;
    PCCERT_CHAIN_CONTEXT chain = NULL;
    CERT_CHAIN_PARA para;
    CERT_CHAIN_POLICY_PARA pol;
    CERT_CHAIN_POLICY_STATUS out;
    HTTPSPolicyCallbackData https;
    LPSTR use[1] = {(LPSTR)(uintptr_t)szOID_PKIX_KP_SERVER_AUTH};
    wchar_t host[256];
    int i, err = X509_V_ERR_UNSPECIFIED;
    (void)arg;
    if (st != NULL && name != NULL && MultiByteToWideChar(CP_UTF8, 0, name, -1, host, 256) > 0) {
        for (i = -1; i < (more != NULL ? sk_X509_num(more) : 0); i++) {
            X509 *c = i < 0 ? X509_STORE_CTX_get0_cert(x) : sk_X509_value(more, i);
            unsigned char *der = NULL;
            int n = i2d_X509(c, &der);
            if (n > 0) {
                (void)CertAddEncodedCertificateToStore(st, X509_ASN_ENCODING, der, (DWORD)n, CERT_STORE_ADD_ALWAYS,
                                                       i < 0 ? &leaf : NULL);
            }
            OPENSSL_free(der);
        }
        memset(&para, 0, sizeof para);
        para.cbSize = sizeof para;
        para.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
        para.RequestedUsage.Usage.cUsageIdentifier = 1;
        para.RequestedUsage.Usage.rgpszUsageIdentifier = use;
        if (leaf != NULL && CertGetCertificateChain(NULL, leaf, NULL, st, &para, 0, NULL, &chain)) {
            memset(&https, 0, sizeof https);
            https.cbStruct = sizeof https;
            https.dwAuthType = AUTHTYPE_SERVER;
            https.pwszServerName = host;
            memset(&pol, 0, sizeof pol);
            pol.cbSize = sizeof pol;
            pol.pvExtraPolicyPara = &https;
            memset(&out, 0, sizeof out);
            out.cbSize = sizeof out;
            if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &pol, &out)) {
                switch ((HRESULT)out.dwError) {
                case S_OK: err = X509_V_OK; break;
                case CERT_E_EXPIRED: err = X509_V_ERR_CERT_HAS_EXPIRED; break;
                case CERT_E_CN_NO_MATCH: err = X509_V_ERR_HOSTNAME_MISMATCH; break;
                default: err = X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY; break;
                }
            }
            CertFreeCertificateChain(chain);
        }
    }
    if (leaf != NULL) {
        CertFreeCertificateContext(leaf);
    }
    if (st != NULL) {
        CertCloseStore(st, 0);
    }
    X509_STORE_CTX_set_error(x, err);
    return err == X509_V_OK;
}

bool os_system_roots(struct ssl_ctx_st *ctx)
{
    const char *own = getenv("SSL_CERT_FILE");
    if (own != NULL && own[0] != '\0') {
        return SSL_CTX_load_verify_locations(ctx, own, NULL) == 1;
    }
    SSL_CTX_set_cert_verify_callback(ctx, by_system, NULL);
    return true;
}

/* --- files ---------------------------------------------------------------------------------------------------------- */

/* UTF-8 to the system's, with room for extra more characters; NULL when it is not UTF-8. A whole path near the old limit of
 * 260 goes in the form that has none. */
static wchar_t *wide(const char *s, size_t extra)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0), i;
    wchar_t *w = n > 0 ? (wchar_t *)malloc(((size_t)n + 8u + extra) * sizeof *w) : NULL;
    if (w != NULL) {
        (void)MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n);
        for (i = 0; i < n; i++) {
            w[i] = w[i] == L'/' ? L'\\' : w[i];
        }
        if (n > 190 && w[0] != 0 && w[1] == L':' && w[2] == L'\\') {
            memmove(w + 4, w, (size_t)n * sizeof *w);
            memcpy(w, L"\\\\?\\", 4 * sizeof *w);
        } else if (n > 190 && w[0] == L'\\' && w[1] == L'\\' && w[2] != L'?' && w[2] != L'.') {
            memmove(w + 7, w + 1, (size_t)(n - 1) * sizeof *w);
            memcpy(w, L"\\\\?\\UNC", 7 * sizeof *w);
        }
    }
    return w;
}

char *os_full_path(const char *path)
{
    wchar_t *w = wide(path, 0), *full = NULL;
    char *out = NULL;
    DWORD n = w != NULL && w[0] != 0 ? GetFullPathNameW(w, 0, NULL, NULL) : 0;
    int m;
    if (n > 0 && (full = (wchar_t *)malloc(n * sizeof *full)) != NULL && GetFullPathNameW(w, n, full, NULL) < n &&
        (m = WideCharToMultiByte(CP_UTF8, 0, full, -1, NULL, 0, NULL, NULL)) > 0 && (out = (char *)malloc((size_t)m)) != NULL) {
        (void)WideCharToMultiByte(CP_UTF8, 0, full, -1, out, m, NULL, NULL);
    }
    free(w);
    free(full);
    return out;
}

/* A folder only its user, the administrators and the system open: C:\\ProgramData and a drive's root let everybody in. */
static bool private_dir(const wchar_t *w)
{
    HANDLE t = NULL;
    union {
        TOKEN_USER u;
        BYTE room[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } me;
    DWORD n = 0;
    LPWSTR sid = NULL;
    wchar_t sddl[300];
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, FALSE};
    bool ok = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t) && GetTokenInformation(t, TokenUser, &me, sizeof me, &n) &&
        ConvertSidToStringSidW(me.u.User.Sid, &sid) &&
        _snwprintf_s(sddl, 300, _TRUNCATE, L"D:P(A;OICI;FA;;;%s)(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", sid) > 0 &&
        ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) {
        ok = CreateDirectoryW(w, &sa) != 0;
        LocalFree(sa.lpSecurityDescriptor);
    }
    if (sid != NULL) {
        LocalFree(sid);
    }
    if (t != NULL) {
        CloseHandle(t);
    }
    return ok;
}

int os_mkdirs(const char *path)
{
    wchar_t *w = wide(path, 0);
    size_t i;
    DWORD at;
    if (w == NULL || w[0] == 0) {
        free(w);
        return OS_ERR;
    }
    for (i = 1;; i++) {
        if (w[i] == L'/' || w[i] == L'\\' || w[i] == 0) {
            wchar_t c = w[i];
            w[i] = 0;
            if (c != 0 || !private_dir(w)) {
                (void)CreateDirectoryW(w, NULL); /* the last look tells: a drive or a folder of another refuses, and is there */
            }
            w[i] = c;
            if (c == 0) {
                break;
            }
        }
    }
    at = GetFileAttributesW(w);
    free(w);
    return at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY) != 0 ? OS_OK : OS_ERR;
}

static int last_error(void)
{
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? OS_NOT_FOUND
           : e == ERROR_SHARING_VIOLATION                         ? OS_IN_USE
                                                                  : OS_ERR;
}

int os_read_file(const char *path, uint8_t **data, size_t *len, size_t max)
{
    wchar_t *w = wide(path, 0);
    HANDLE h;
    LARGE_INTEGER sz;
    DWORD got = 0;
    uint8_t *b;
    int rc;
    if (w == NULL) {
        return OS_ERR;
    }
    h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    rc = h == INVALID_HANDLE_VALUE ? last_error() : OS_OK;
    free(w);
    if (rc != OS_OK) {
        return rc == OS_NOT_FOUND ? OS_NOT_FOUND : OS_ERR;
    }
    if (!GetFileSizeEx(h, &sz) || (uint64_t)sz.QuadPart > max || sz.QuadPart > 0x7FFFFFFF ||
        (b = (uint8_t *)malloc((size_t)sz.QuadPart + 1u)) == NULL) {
        CloseHandle(h);
        return OS_ERR;
    }
    if (!ReadFile(h, b, (DWORD)sz.QuadPart, &got, NULL) || got != (DWORD)sz.QuadPart) {
        CloseHandle(h);
        free(b);
        return OS_ERR;
    }
    CloseHandle(h);
    *data = b;
    *len = got;
    return OS_OK;
}

int os_write_file(const char *path, const void *data, size_t len)
{
    wchar_t *w = wide(path, 0), *tmp = wide(path, 4);
    HANDLE h;
    DWORD put = 0;
    int rc = OS_ERR, i;
    if (w != NULL && tmp != NULL && len <= 0x7FFFFFFF) {
        wcscat(tmp, L".tmp");
        h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            rc = WriteFile(h, data, (DWORD)len, &put, NULL) && put == (DWORD)len && FlushFileBuffers(h) ? OS_OK : OS_ERR;
            CloseHandle(h);
            if (rc == OS_OK) {
                rc = OS_ERR;
                for (i = 0; i < 20 && rc != OS_OK; i++) { /* an antivirus or an indexer may hold the old one a moment */
                    if (i > 0) {
                        Sleep(25);
                    }
                    rc = MoveFileExW(tmp, w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? OS_OK : OS_ERR;
                }
            }
            if (rc != OS_OK) {
                (void)DeleteFileW(tmp);
            }
        }
    }
    free(w);
    free(tmp);
    return rc;
}

int os_remove_file(const char *path)
{
    wchar_t *w = wide(path, 0);
    int rc;
    if (w == NULL) {
        return OS_ERR;
    }
    rc = DeleteFileW(w) ? OS_OK : last_error();
    free(w);
    return rc == OS_NOT_FOUND ? OS_OK : rc == OS_OK ? OS_OK : OS_ERR;
}

int os_list_dir(const char *path, void (*fn)(void *ctx, const char *name), void *ctx)
{
    wchar_t *w = wide(path, 2);
    WIN32_FIND_DATAW d;
    HANDLE h;
    char name[600];
    if (w == NULL) {
        return OS_ERR;
    }
    wcscat(w, L"\\*");
    h = FindFirstFileW(w, &d);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        return OS_ERR;
    }
    do {
        if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && d.cFileName[0] != L'.' &&
            WideCharToMultiByte(CP_UTF8, 0, d.cFileName, -1, name, sizeof name, NULL, NULL) > 0) {
            fn(ctx, name);
        }
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return OS_OK;
}

struct os_lock {
    HANDLE h;
};

int os_lock_file(const char *path, os_lock_t **out)
{
    wchar_t *w = wide(path, 0);
    os_lock_t *l = (os_lock_t *)malloc(sizeof *l);
    int rc = OS_ERR;
    if (w != NULL && l != NULL) {
        /* shared with nobody: the system lets it go when the program ends, however it ends */
        l->h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        rc = l->h != INVALID_HANDLE_VALUE ? OS_OK : last_error();
    }
    free(w);
    if (rc != OS_OK) {
        free(l);
        return rc == OS_IN_USE ? OS_IN_USE : OS_ERR;
    }
    *out = l;
    return OS_OK;
}

void os_unlock_file(os_lock_t *l)
{
    if (l != NULL) {
        CloseHandle(l->h);
        free(l);
    }
}

static int from_blob(DATA_BLOB *o, uint8_t **out, size_t *out_len)
{
    *out = (uint8_t *)malloc(o->cbData > 0 ? o->cbData : 1);
    if (*out != NULL) {
        memcpy(*out, o->pbData, o->cbData);
        *out_len = o->cbData;
    }
    SecureZeroMemory(o->pbData, o->cbData);
    LocalFree(o->pbData);
    return *out != NULL ? OS_OK : OS_ERR;
}

int os_protect(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len)
{
    DATA_BLOB i, o;
    i.pbData = (BYTE *)(uintptr_t)in;
    i.cbData = (DWORD)len;
    return CryptProtectData(&i, L"ThingFace", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &o) ? from_blob(&o, out, out_len)
                                                                                                 : OS_ERR;
}

int os_unprotect(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len)
{
    DATA_BLOB i, o;
    i.pbData = (BYTE *)(uintptr_t)in;
    i.cbData = (DWORD)len;
    return CryptUnprotectData(&i, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &o) ? from_blob(&o, out, out_len)
                                                                                           : OS_ERR;
}

bool os_others_can_read(const char *path)
{
    (void)path; /* the secret in it is enciphered for its user */
    return false;
}
