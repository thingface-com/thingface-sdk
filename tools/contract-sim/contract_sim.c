/* A device with a contract, from the command line: it publishes the state of a simulated thermostat (the contract `demo`, in
 * three versions) by the SDK of a computer, against any gateway. For the test environment (a second device, load) and for
 * tests/test_contract_sim.py. One process, one device: many of them are many processes, each with a data folder.
 * README.md has the options and examples. */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "demo.h"
#include "os.h"
#include "records.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile sig_atomic_t g_stop;
static uint32_t g_slow_callback;

static void on_signal(int n)
{
    (void)n;
    g_stop = 1;
}

static void on_log(int level, const char *msg, void *ctx)
{
    if (level <= *(const int *)ctx) {
        printf("log %d %s\n", level, msg);
    }
}

static void on_event(const devui_event_t *e, void *ctx)
{
    (void)ctx;
    switch (e->type) {
    case DEVUI_EV_ONLINE: printf("ev online\n"); break;
    case DEVUI_EV_OFFLINE: printf("ev offline reason=%u code=%u\n", (unsigned)e->result, (unsigned)e->close_code); break;
    case DEVUI_EV_SESSION_OPEN: printf("ev open session=%u kind=%u\n", (unsigned)e->session, (unsigned)e->session_kind); break;
    case DEVUI_EV_SESSION_CLOSE: printf("ev close session=%u\n", (unsigned)e->session); break;
    case DEVUI_EV_PAIR_CODE:
        printf("ev pair code=%s url=%s\n", e->pair_code, e->pair_url != NULL ? e->pair_url : "-");
        break;
    case DEVUI_EV_PAIRED: printf("ev paired\n"); break;
    case DEVUI_EV_UNPAIRED: printf("ev unpaired\n"); break;
    case DEVUI_EV_OWNER_CHANGED: printf("ev owner generation=%lu\n", (unsigned long)e->owner_gen); break;
    case DEVUI_EV_HISTORY_SAMPLE:
    case DEVUI_EV_HISTORY_WANT: records_event(e); break;
    case DEVUI_EV_HISTORY_STORED:
        printf("ev stored series=%lu last=%lu ok=%d\n", (unsigned long)e->history->series, (unsigned long)e->history->number,
               (int)e->history->stored);
        records_event(e);
        break;
    default: break;
    }
    os_sleep_ms(g_slow_callback);
}

static void on_message(const devui_msg_t *m, void *ctx)
{
    (void)ctx;
    printf("msg session=%u len=%lu\n", (unsigned)m->session, (unsigned long)m->len);
    os_sleep_ms(g_slow_callback);
}

static void stats(uint32_t published)
{
    static const char *const STATE[] = {"offline", "waiting", "on"};
    devui_history_status_t h;
    records_count_t c;
    memset(&h, 0, sizeof h);
    if (devui_history_status(&h) == DEVUI_OK) {
        printf("history state=%s pending=%d series=%lu first=%lu unsent=%lu next=%lu used=%lu dropped=%lu refused=%lu "
               "published=%lu time=%lld\n",
               STATE[h.state], (int)h.pending, (unsigned long)h.series, (unsigned long)h.first, (unsigned long)h.unsent,
               (unsigned long)h.next, (unsigned long)h.used, (unsigned long)h.dropped, (unsigned long)h.refused,
               (unsigned long)published, (long long)devui_time_ms());
    }
    records_count(&c);
    if (c.kept + c.waiting > 0) {
        printf("store kept=%lu waiting=%lu given=%lu stored=%lu refused=%lu\n", c.kept, c.waiting, c.given, c.stored, c.refused);
    }
}

static char *file(const char *path, size_t *n)
{
    uint8_t *b = NULL;
    char *text;
    if (os_read_file(path, &b, n, 4u << 20) != OS_OK || (text = (char *)calloc(1, *n + 1u)) == NULL) {
        fprintf(stderr, "contract_sim: %s cannot be read\n", path);
        exit(2);
    }
    memcpy(text, b, *n);
    free(b);
    return text;
}

static int usage(const char *why)
{
    fprintf(stderr,
            "contract_sim: %s\n"
            "contract_sim --data DIR [--host H --port N --ca FILE] [--product KEY] [--token FILE] [--pair]\n"
            "  --contract 1|2|3     the version of the contract `demo`; 3 keeps the samples in --store\n"
            "  --publish MS         between two publish() (200)\n"
            "  --sim thermostat|steady|noise, --cycle S (600)\n"
            "  --store FILE         the samples of --contract 3\n"
            "  --slow-store MS, --slow-callback MS, --slow-loop MS (one publish() in ten waits)\n"
            "  --freeze-at S        no publish() from then on, with the SDK running\n"
            "  --late MS            the first publish() only this long after the start\n"
            "  --seconds S          ends by itself; without it, at Ctrl+C\n"
            "  --flush MS           at the end, waits for the cloud to confirm the samples (5000)\n"
            "  --stats S            a line of the history's numbers (10; 0: none)\n"
            "  --local PORT, --ui DIR (bundle.dvu and bundle.manifest.json of devui_pack.py), --vault, --note TEXT, --log 0..3\n",
            why);
    return 2;
}

int main(int argc, char **argv)
{
    static const demo_version_t *const VERSIONS[] = {&demo_v1, &demo_v2, &demo_v3};
    static devui_config_t cfg = DEVUI_CONFIG_DEFAULT(); /* what it points to lives as long as the program */
    const char *store = NULL, *ui = NULL;
    uint32_t version = 1, every = 200, slow_store = 0, slow_loop = 0, late = 0, flush = 5000, stat = 10;
    double freeze = -1, seconds = -1;
    int level = 1, i;
    bool pair = false, frozen = false;
    uint64_t start, next, next_stat;
    demo_input_t in;
    devui_err_t rc;
    memset(&in, 0, sizeof in);
    in.cycle_s = 600;
    in.note = "contract_sim";
    (void)setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
#ifdef _WIN32
    (void)setvbuf(stdout, NULL, _IONBF, 0); /* no line buffer there */
#endif
    cfg.fw_version = "1.0.0";
    cfg.log = on_log;
    cfg.log_ctx = &level;
    for (i = 1; i < argc; i++) {
        const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        size_t n = 0;
        if (strcmp(k, "--pair") == 0) {
            pair = true;
            continue;
        }
        if (strcmp(k, "--vault") == 0) {
            cfg.vault = true;
            continue;
        }
        if (v == NULL) {
            return usage(k);
        }
        i++;
        if (strcmp(k, "--data") == 0) {
            cfg.data_dir = v;
        } else if (strcmp(k, "--host") == 0) {
            cfg.host = v;
        } else if (strcmp(k, "--port") == 0) {
            cfg.port = (uint16_t)atoi(v);
        } else if (strcmp(k, "--ca") == 0) {
            cfg.ca_pem = file(v, &n);
        } else if (strcmp(k, "--product") == 0) {
            cfg.project_key = v;
        } else if (strcmp(k, "--token") == 0) { /* a file: a secret never goes in the command line */
            char *t = file(v, &n);
            t[strcspn(t, "\r\n")] = '\0';
            cfg.provision_token = t;
        } else if (strcmp(k, "--contract") == 0) {
            version = (uint32_t)atoi(v);
        } else if (strcmp(k, "--publish") == 0) {
            every = (uint32_t)atoi(v);
        } else if (strcmp(k, "--sim") == 0) {
            in.sim = strcmp(v, "steady") == 0 ? DEMO_STEADY : strcmp(v, "noise") == 0 ? DEMO_NOISE : DEMO_THERMOSTAT;
            if (in.sim == DEMO_THERMOSTAT && strcmp(v, "thermostat") != 0) {
                return usage(v);
            }
        } else if (strcmp(k, "--cycle") == 0) {
            in.cycle_s = atof(v);
        } else if (strcmp(k, "--store") == 0) {
            store = v;
        } else if (strcmp(k, "--slow-store") == 0) {
            slow_store = (uint32_t)atoi(v);
        } else if (strcmp(k, "--slow-callback") == 0) {
            g_slow_callback = (uint32_t)atoi(v);
        } else if (strcmp(k, "--slow-loop") == 0) {
            slow_loop = (uint32_t)atoi(v);
        } else if (strcmp(k, "--freeze-at") == 0) {
            freeze = atof(v);
        } else if (strcmp(k, "--late") == 0) {
            late = (uint32_t)atoi(v);
        } else if (strcmp(k, "--seconds") == 0) {
            seconds = atof(v);
        } else if (strcmp(k, "--flush") == 0) {
            flush = (uint32_t)atoi(v);
        } else if (strcmp(k, "--stats") == 0) {
            stat = (uint32_t)atoi(v);
        } else if (strcmp(k, "--local") == 0) {
            cfg.local_port = (uint16_t)atoi(v);
        } else if (strcmp(k, "--ui") == 0) {
            ui = v;
        } else if (strcmp(k, "--note") == 0) {
            in.note = v;
        } else if (strcmp(k, "--log") == 0) {
            level = atoi(v);
        } else {
            return usage(k);
        }
    }
    if (cfg.data_dir == NULL || version < 1 || version > 3 || in.cycle_s < 1 || every == 0) {
        return usage("--data, --contract 1 to 3, --cycle from 1, --publish from 1");
    }
    if ((store != NULL) != (version == 3)) {
        return usage("--store goes with --contract 3, which keeps the samples there");
    }
    if (ui != NULL) {
        char path[700];
        size_t n = 0;
        snprintf(path, sizeof path, "%s/bundle.dvu", ui);
        cfg.bundle = (const uint8_t *)file(path, &n);
        cfg.bundle_size = n;
        snprintf(path, sizeof path, "%s/bundle.manifest.json", ui);
        cfg.manifest = (const uint8_t *)file(path, &n);
        cfg.manifest_size = n;
    }
    if (store != NULL && !records_open(store, slow_store)) {
        fprintf(stderr, "contract_sim: %s cannot be opened\n", store);
        return 1;
    }
    (void)signal(SIGINT, on_signal);
    (void)signal(SIGTERM, on_signal);
#ifdef SIGBREAK
    (void)signal(SIGBREAK, on_signal); /* Windows: what another program can send */
#endif
    devui_on_event(on_event, NULL);
    devui_on_message(on_message, NULL);
    start = os_mono_ms();
    if (late == 0 && store == NULL) {
        rc = VERSIONS[version - 1]->publish(&in); /* before the start: the first connection announces the contract */
        in.n++;
        if (rc != DEVUI_OK) {
            fprintf(stderr, "contract_sim: publish %x\n", (unsigned)rc);
            return 1;
        }
    }
    rc = devui_start(&cfg);
    if (rc != DEVUI_OK) {
        fprintf(stderr, "contract_sim: start %x\n", (unsigned)rc);
        return 1;
    }
    if (late == 0 && store != NULL) { /* after the start, which knows the owner: a record says whose it is */
        (void)VERSIONS[version - 1]->publish(&in);
        in.n++;
    }
    printf("device %s contract=%lu\n", devui_device_id(), (unsigned long)version);
    if (pair && (rc = devui_pair_begin()) != DEVUI_OK && rc != DEVUI_ERR_HAS_OWNER) {
        printf("pair %x\n", (unsigned)rc);
    }
    if (cfg.local_port != 0) {
        char secret[DEVUI_LOCAL_SECRET_SIZE] = "";
        rc = devui_local();
        (void)devui_local_secret(secret, sizeof secret);
        printf("local port=%u rc=%x password=%s\n", (unsigned)cfg.local_port, (unsigned)rc, secret);
    }
    next = start + (late != 0 ? late : every);
    next_stat = start + stat * 1000u;
    while (!g_stop && (seconds < 0 || (double)(os_mono_ms() - start) < seconds * 1000.0)) {
        uint64_t now = os_mono_ms();
        if (now >= next) {
            next = now - next > every ? now + every : next + every;
            in.t = (double)(now - start) / 1000.0;
            if (freeze >= 0 && in.t >= freeze) {
                if (!frozen) {
                    printf("frozen\n");
                }
                frozen = true;
            } else {
                (void)VERSIONS[version - 1]->publish(&in);
                in.n++;
                if (slow_loop != 0 && in.n % 10u == 0) {
                    os_sleep_ms(slow_loop);
                }
            }
        }
        if (stat != 0 && now >= next_stat) {
            next_stat += stat * 1000u;
            stats(in.n);
        }
        now = os_mono_ms();
        if (next > now) {
            os_sleep_ms(next - now < 50u ? (uint32_t)(next - now) : 50u);
        }
    }
    rc = devui_history_flush(flush);
    printf("flush %x\n", (unsigned)rc);
    stats(in.n);
    (void)devui_stop();
    records_close();
    return 0;
}
