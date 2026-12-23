/* A program that is a device of ThingFace: it pairs by a code in the terminal, answers the page and tells how long it has been
 * up, every 5 seconds. Linux and Windows.
 *
 *     ola <data folder> [pk_...]
 *
 * On Windows, as a service (README.md): ola --servico <data folder> [pk_...] */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdlib.h>
#define pausa(ms) Sleep(ms)
#else
#include <time.h>
#define pausa(ms) nanosleep(&(struct timespec){(ms) / 1000, (long)((ms) % 1000) * 1000000L}, NULL)
#endif

#include "devui.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t parar;

static void no_sinal(int s)
{
    (void)s;
    parar = 1; /* never a function of the SDK in a signal handler */
}

/* The callbacks run in the SDK's thread: short, never blocking. */
static void no_evento(const devui_event_t *e, void *ctx)
{
    (void)ctx;
    switch (e->type) {
    case DEVUI_EV_ONLINE: printf("na nuvem\n"); break;
    case DEVUI_EV_OFFLINE: printf("fora da nuvem (motivo %u, código %u)\n", e->result, e->close_code); break;
    case DEVUI_EV_PAIR_CODE:
        printf("código de pareamento: %.4s-%s  %s\n", e->pair_code, e->pair_code + 4, e->pair_url != NULL ? e->pair_url : "");
        break;
    case DEVUI_EV_PAIR_BUTTON: /* the portal asks who is at the machine; here, a machine nobody touches says no by silence */
        printf("o portal pede a confirmação na máquina\n");
        break;
    case DEVUI_EV_PAIRED: printf("pareado\n"); break;
    case DEVUI_EV_UNPAIRED: (void)devui_pair_begin(); break; /* unlinked in the portal: a new code */
    case DEVUI_EV_SESSION_OPEN: printf("aba %u abriu (papel %u)\n", e->session, e->role); break;
    default: break;
    }
    fflush(stdout);
}

static void na_mensagem(const devui_msg_t *m, void *ctx)
{
    (void)ctx;
    if ((m->flags & DEVUI_REQUEST) != 0) {
        (void)devui_reply(m, m->data, m->len); /* the same back */
    }
}

static int roda(const char *pasta, const char *produto)
{
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    time_t inicio = time(NULL);
    devui_err_t rc;
    int n;
    cfg.data_dir = pasta;
    cfg.fw_version = "1.0.0";
    cfg.project_key = produto;
    devui_on_event(no_evento, NULL);
    devui_on_message(na_mensagem, NULL);
    rc = devui_start(&cfg);
    if (rc != DEVUI_OK) {
        fprintf(stderr, "devui_start: %s\n",
                rc == DEVUI_ERR_DATA_IN_USE      ? "outro programa usa esta pasta"
                : rc == DEVUI_ERR_OTHER_PRODUCT ? "esta pasta é de um dispositivo de outro produto"
                                                : "falhou (o motivo está acima)");
        return 1;
    }
    printf("dispositivo %s\n", devui_device_id());
    (void)devui_pair_begin(); /* DEVUI_ERR_HAS_OWNER: paired already */
    for (n = 0; !parar; n++) {
        if (n % 10 == 0 && devui_status() == DEVUI_STATUS_ONLINE) {
            char b[40];
            int len = snprintf(b, sizeof b, "{\"no_ar_s\":%ld}", (long)(time(NULL) - inicio));
            (void)devui_send(DEVUI_ALL, b, (size_t)len, DEVUI_TEXT | DEVUI_STATE);
        }
        pausa(500);
    }
    (void)devui_stop();
    printf("parado\n");
    return 0;
}

#ifdef _WIN32
static SERVICE_STATUS_HANDLE g_servico;
static const char *g_pasta, *g_produto;

static void diz(DWORD estado)
{
    SERVICE_STATUS st = {SERVICE_WIN32_OWN_PROCESS, 0, 0, NO_ERROR, 0, 0, 0};
    st.dwCurrentState = estado;
    st.dwControlsAccepted = estado == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    st.dwWaitHint = estado == SERVICE_STOP_PENDING ? 10000 : 0;
    SetServiceStatus(g_servico, &st);
}

static void WINAPI no_controle(DWORD c)
{
    if (c == SERVICE_CONTROL_STOP || c == SERVICE_CONTROL_SHUTDOWN) {
        diz(SERVICE_STOP_PENDING);
        parar = 1;
    }
}

static void WINAPI servico(DWORD n, LPSTR *v)
{
    (void)n;
    (void)v;
    g_servico = RegisterServiceCtrlHandlerA("ola", no_controle);
    diz(SERVICE_RUNNING);
    (void)roda(g_pasta, g_produto);
    diz(SERVICE_STOPPED);
}
#endif

static int programa(int argc, char **argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    if (argc >= 3 && strcmp(argv[1], "--servico") == 0) {
        SERVICE_TABLE_ENTRYA t[] = {{"ola", servico}, {NULL, NULL}};
        g_pasta = argv[2];
        g_produto = argc > 3 ? argv[3] : NULL;
        return StartServiceCtrlDispatcherA(t) ? 0 : 1;
    }
#endif
    if (argc < 2) {
        fprintf(stderr, "uso: %s <pasta de dados> [pk_...]\n", argv[0]);
        return 2;
    }
    signal(SIGINT, no_sinal);
    signal(SIGTERM, no_sinal);
    return roda(argv[1], argc > 2 ? argv[2] : NULL);
}

#ifdef _WIN32
/* The SDK takes UTF-8, and main's argv is in the machine's old code page: a folder with an accent would not open. */
int wmain(int argc, wchar_t **argv)
{
    char **u = (char **)calloc((size_t)argc + 1u, sizeof *u);
    int i;
    for (i = 0; u != NULL && i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, NULL, 0, NULL, NULL);
        u[i] = (char *)calloc((size_t)n + 1u, 1);
        if (u[i] == NULL) {
            return 1;
        }
        (void)WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, u[i], n, NULL, NULL);
    }
    return u != NULL ? programa(argc, u) : 1;
}
#else
int main(int argc, char **argv)
{
    return programa(argc, argv);
}
#endif
