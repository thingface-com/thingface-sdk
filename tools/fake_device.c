/* The "fake device" of the F0 (T1.5): N devices of the C core, each with its own P-256 key, over the POSIX port,
 * all in one thread. Used to test the gateway and, later, the storm of T8.4.
 *
 *   fake_device --host localhost --address 127.0.0.1 --port 8443 --roots test-ca/roots.pem -n 1000 -t 30
 *   fake_device --print-ids -n 1000 --seed 7      (the device_ids, one per line, for the gateway's devices file)
 *   --project-key K: send PROJECT_KEY K in the HELLO; --echo: answer requests and echo data
 *   --bundle B --manifest M: embed the DVU1 container B; --tamper: change one byte of it after the SDK hashed it,
 *   so the upload carries other bytes than the HELLO announced (control of T5.4); --cut-at N: once device 0 has
 *   sent N bytes of the upload, exit at once without closing anything, like a power cut (exit code 3); --print-retry:
 *   print how long device 0 waits each time it goes back to WAIT_RETRY (the reaction to a close code, T6.1), and when
 *   it reaches READY, both with the milliseconds since the start (em_ms);
 *   --forge: sign the HELLO with another key than the one announced (control of T6.3)
 *   --print-upload: print when device 0 starts uploading the bundle (the offset the cloud asked for) and when it stops
 *   (BUNDLE_DONE, or the connection gone), with the bytes sent in between and the milliseconds: a resumed upload
 *   sends only what was missing (F2 T3.2)
 *   --pair: each device asks for a pairing code at start, and again after UNPAIRED, as the LED example does (back to
 *   the limbo after a 4410, ready to pair again), and every pairing event is printed (F1 T2.6); --press N: on
 *   a BUTTON, press the button N times; --reset-after S: device 0 makes a factory reset S seconds after the start
 *   (UNPAIR, close, new key) and connects again as a new device; --proto10: announce 1.0 and ignore PAIR as an unknown
 *   type (control of F1 T1.4); a change of owner (OWNER_CHANGED, F2 T6.2) is always printed, with its generation
 *
 * With --seed, device i gets the key SHA-256(seed || i): the same ids every run. Exits 0 when every device was READY
 * at the end. */

#define _POSIX_C_SOURCE 200809L

#include "devui/devui_posix.h"
#include "devui/devui_version.h"

#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void seed_key(unsigned seed, unsigned i, uint8_t out[32])
{
    uint8_t in[8];
    unsigned int len = 0;
    in[0] = (uint8_t)(seed >> 24);
    in[1] = (uint8_t)(seed >> 16);
    in[2] = (uint8_t)(seed >> 8);
    in[3] = (uint8_t)seed;
    in[4] = (uint8_t)(i >> 24);
    in[5] = (uint8_t)(i >> 16);
    in[6] = (uint8_t)(i >> 8);
    in[7] = (uint8_t)i;
    (void)EVP_Digest(in, sizeof in, out, &len, EVP_sha256(), NULL);
}

/* The whole file, or NULL. */
static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf = NULL;
    long n;
    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
        buf = (uint8_t *)malloc((size_t)n);
        if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
            free(buf);
            buf = NULL;
        }
        *len = (size_t)n;
    }
    fclose(f);
    return buf;
}

static unsigned press_n; /* --press */
static int repair;       /* an UNPAIRED came: --pair asks for a new code from the main loop */

/* One line per pairing event; the code shown with the hyphen of the display (spec §6.4). */
static void on_pair(devui_posix_t *d, const devui_pair_event_t *e)
{
    unsigned i;
    switch (e->kind) {
    case DEVUI_PAIR_EV_CODE:
        printf("pareamento: %s código %.4s-%.4s (%u s) url %s\n", devui_posix_device_id(d), e->code, e->code + 4,
               (unsigned)e->ttl_s, e->url != NULL ? e->url : "(sem base)");
        break;
    case DEVUI_PAIR_EV_BUTTON:
        printf("pareamento: %s botão por %u s, %u aperto(s)\n", devui_posix_device_id(d), (unsigned)e->ttl_s, press_n);
        for (i = 0; i < press_n; i++) {
            (void)devui_conn_pair_confirm(devui_posix_conn(d));
        }
        break;
    case DEVUI_PAIR_EV_PAIRED:
        printf("pareamento: %s pareado\n", devui_posix_device_id(d));
        break;
    case DEVUI_PAIR_EV_UNPAIRED:
        printf("pareamento: %s desvinculado\n", devui_posix_device_id(d));
        repair = 1;
        break;
    case DEVUI_PAIR_EV_ACCEPTED: /* F2: the cloud has the code (its CODE_ACK, spec §6.4, P63) */
        printf("pareamento: %s aceito %.4s-%.4s (%u s)\n", devui_posix_device_id(d), e->code, e->code + 4,
               (unsigned)e->ttl_s);
        break;
    }
    fflush(stdout);
}

/* F2 T6.2: the change of owner, with the new generation of the ownership. */
static void on_owner_changed(devui_posix_t *d, uint32_t owner_gen)
{
    printf("dono: %s trocou, geração %lu\n", devui_posix_device_id(d), (unsigned long)owner_gen);
    fflush(stdout);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

int main(int argc, char **argv)
{
    devui_posix_config_t pc;
    devui_conn_config_t cc;
    devui_posix_t **devs;
    unsigned n = 1, seconds = 10, seed = 0, i;
    unsigned long cut_at = 0;
    int has_seed = 0, print_ids = 0, tamper = 0, print_retry = 0, pair = 0, proto10 = 0, print_upload = 0, a;
    int up_was = 0;       /* --print-upload: device 0 was uploading at the last poll */
    uint32_t up_out0 = 0; /* the port's bundle bytes before the poll in which this upload started */
    uint64_t up_t0 = 0;   /* the start of that poll */
    unsigned reset_after = 0;
    devui_conn_state_t last_state = DEVUI_CONN_STOPPED;
    uint8_t *bundle = NULL;
    const char *project_key = NULL, *bundle_path = NULL, *manifest_path = NULL;
    uint64_t start, last_print = 0;

    memset(&pc, 0, sizeof pc);
    pc.host = "localhost";
    pc.port = 8443;
    pc.roots_pem = "test-ca/roots.pem";
    for (a = 1; a < argc; a++) {
        const char *v = a + 1 < argc ? argv[a + 1] : "";
        if (strcmp(argv[a], "--host") == 0) {
            pc.host = v, a++;
        } else if (strcmp(argv[a], "--address") == 0) {
            pc.address = v, a++;
        } else if (strcmp(argv[a], "--port") == 0) {
            pc.port = atoi(v), a++;
        } else if (strcmp(argv[a], "--roots") == 0) {
            pc.roots_pem = v, a++;
        } else if (strcmp(argv[a], "-n") == 0) {
            n = (unsigned)strtoul(v, NULL, 10), a++;
        } else if (strcmp(argv[a], "-t") == 0) {
            seconds = (unsigned)strtoul(v, NULL, 10), a++;
        } else if (strcmp(argv[a], "--seed") == 0) {
            seed = (unsigned)strtoul(v, NULL, 10), has_seed = 1, a++;
        } else if (strcmp(argv[a], "--bundle") == 0) {
            bundle_path = v, a++;
        } else if (strcmp(argv[a], "--manifest") == 0) {
            manifest_path = v, a++;
        } else if (strcmp(argv[a], "--project-key") == 0) {
            project_key = v, a++;
        } else if (strcmp(argv[a], "--cut-at") == 0) {
            cut_at = strtoul(v, NULL, 10), a++;
        } else if (strcmp(argv[a], "--forge") == 0) {
            pc.forge_key = true; /* control of T6.3 */
        } else if (strcmp(argv[a], "--pair") == 0) {
            pair = 1;
        } else if (strcmp(argv[a], "--press") == 0) {
            press_n = (unsigned)strtoul(v, NULL, 10), a++;
        } else if (strcmp(argv[a], "--reset-after") == 0) {
            reset_after = (unsigned)strtoul(v, NULL, 10), a++;
        } else if (strcmp(argv[a], "--proto10") == 0) {
            proto10 = 1;
        } else if (strcmp(argv[a], "--print-upload") == 0) {
            print_upload = 1;
        } else if (strcmp(argv[a], "--print-retry") == 0) {
            print_retry = 1;
        } else if (strcmp(argv[a], "--tamper") == 0) {
            tamper = 1;
        } else if (strcmp(argv[a], "--echo") == 0) {
            pc.echo = true;
        } else if (strcmp(argv[a], "--print-ids") == 0) {
            print_ids = 1;
        } else {
            fprintf(stderr, "opção desconhecida: %s\n", argv[a]);
            return 2;
        }
    }

    memset(&cc, 0, sizeof cc);
    cc.sdk_version = devui_version();
    cc.platform_version = "posix";
    cc.chip = "pc";
    cc.max_rx_frame = 1024;
    cc.max_rx_msg = 4096;
    cc.session_window = 4096;
    cc.max_tx_msg = 4096;
    cc.max_sessions = 4;
    if (bundle_path != NULL) {
        /* the UI of every device, as devui_add_bundle would embed it (T5.3) */
        bundle = read_file(bundle_path, &cc.bundle_size);
        cc.bundle = bundle;
        if (bundle == NULL) {
            fprintf(stderr, "não li %s\n", bundle_path);
            return 2;
        }
        if (manifest_path != NULL) {
            cc.manifest = read_file(manifest_path, &cc.manifest_size);
        }
    }
    cc.project_key = project_key; /* the gateway's load_project_key gives these devices the test owner (T2.5) */
    cc.proto_1_0 = proto10 != 0;
    pc.on_pair = on_pair;
    pc.on_owner_changed = on_owner_changed;

    devs = (devui_posix_t **)calloc(n, sizeof *devs);
    if (devs == NULL) {
        return 1;
    }
    for (i = 0; i < n; i++) {
        uint8_t k[32];
        if (has_seed) {
            seed_key(seed, i, k);
        }
        cc.boot_id = i;
        devs[i] = devui_posix_new(&pc, has_seed ? k : NULL, &cc);
        if (devs[i] == NULL) {
            fprintf(stderr, "dispositivo %u não foi criado\n", i);
            while (i > 0) {
                devui_posix_free(devs[--i]);
            }
            free(devs);
            free(bundle);
            return 1;
        }
        if (print_ids) {
            printf("%s\n", devui_posix_device_id(devs[i]));
        }
    }
    if (print_ids) {
        /* freed so that LeakSanitizer does not end the process before stdout is flushed (the ids came out empty) */
        fflush(stdout);
        for (i = 0; i < n; i++) {
            devui_posix_free(devs[i]);
        }
        free(devs);
        free(bundle);
        return 0;
    }
    if (tamper && bundle != NULL) {
        bundle[cc.bundle_size / 2] ^= 0x01u; /* after init: the HELLO keeps the hash of the original */
    }

    /* the first attempt of a deliberate start: U[0, 2 s] (scope §6.9) */
    for (i = 0; i < n; i++) {
        devui_conn_start(devui_posix_conn(devs[i]), DEVUI_START_DELIBERATE);
        if (pair) {
            int rc = devui_conn_pair_begin(devui_posix_conn(devs[i])); /* offline: the code is born at once */
            if (rc != DEVUI_OK) {
                printf("pareamento: %s devui_conn_pair_begin recusou (%d)\n", devui_posix_device_id(devs[i]), rc);
            }
        }
    }
    start = now_ms();
    for (;;) {
        uint64_t t = now_ms();
        unsigned ready = 0, connects = 0, data_in = 0, ready_events = 0;
        devui_posix_poll(devs, n, 20);
        if (print_retry) {
            const devui_conn_t *c0 = devui_posix_conn(devs[0]);
            if (c0->state == DEVUI_CONN_WAIT_RETRY && last_state != DEVUI_CONN_WAIT_RETRY) {
                uint64_t now = now_ms();
                printf("espera_ms=%llu em_ms=%llu\n", (unsigned long long)(c0->deadline > now ? c0->deadline - now : 0),
                       (unsigned long long)(now - start));
                fflush(stdout);
            }
            if (c0->state == DEVUI_CONN_READY && last_state != DEVUI_CONN_READY) {
                printf("pronto em_ms=%llu\n", (unsigned long long)(now_ms() - start));
                fflush(stdout);
            }
            last_state = c0->state;
        }
        if (print_upload) {
            /* the bytes come from the port's count of BUNDLE_CHUNK frames, not from the core: the offset the upload
             * started from is the one it reached minus what went out since the last poll without an upload. The
             * WANT (in the HELLO_ACK, or a BUNDLE_WANT later on the same connection, after a WAIT or a DONE) and the
             * first chunks come in one poll, so the upload started at most 20 ms after that poll's t */
            const devui_conn_t *c0 = devui_posix_conn(devs[0]);
            uint32_t out = devui_posix_stats(devs[0]).bundle_out;
            int ready_now = c0->state == DEVUI_CONN_READY;
            int up = c0->uploading && ready_now;
            if (up && !up_was) {
                up_t0 = t;
                printf("upload: começa no byte %lu de %lu em_ms=%llu\n",
                       (unsigned long)c0->upload_offset - (unsigned long)(out - up_out0),
                       (unsigned long)cc.bundle_size, (unsigned long long)(up_t0 - start));
                fflush(stdout);
            } else if (!up && up_was) {
                printf("upload: para no byte %lu (%s), enviados=%lu desde o byte %lu em %llu ms\n",
                       (unsigned long)c0->upload_offset, ready_now ? "BUNDLE_DONE" : "conexão caiu",
                       (unsigned long)(out - up_out0),
                       (unsigned long)c0->upload_offset - (unsigned long)(out - up_out0),
                       (unsigned long long)(now_ms() - up_t0));
                fflush(stdout);
            }
            if (!up) {
                up_out0 = out; /* no upload open: what went out so far belongs to none that may start next */
            }
            up_was = up;
        }
        if (pair && repair) {
            repair = 0;
            for (i = 0; i < n; i++) {
                if (!devui_posix_conn(devs[i])->pair_active) {
                    (void)devui_conn_pair_begin(devui_posix_conn(devs[i])); /* refused (owned) for the others */
                }
            }
        }
        if (reset_after > 0 && t - start >= (uint64_t)reset_after * 1000u) {
            bool sent = false;
            const char *old = devui_posix_device_id(devs[0]);
            char was[27];
            snprintf(was, sizeof was, "%s", old);
            reset_after = 0;
            if (devui_posix_factory_reset(devs[0], &sent) != DEVUI_OK) {
                printf("pareamento: reset de fábrica falhou\n");
                return 1;
            }
            printf("pareamento: reset de fábrica de %s (%s UNPAIR): agora %s\n", was, sent ? "com" : "sem",
                   devui_posix_device_id(devs[0]));
            fflush(stdout);
            devui_conn_start(devui_posix_conn(devs[0]), DEVUI_START_DELIBERATE);
            if (pair) {
                (void)devui_conn_pair_begin(devui_posix_conn(devs[0]));
            }
        }
        if (cut_at > 0 && devui_posix_conn(devs[0])->upload_offset >= cut_at) {
            printf("corte: upload em %lu de %lu bytes\n", (unsigned long)devui_posix_conn(devs[0])->upload_offset,
                   (unsigned long)cc.bundle_size);
            fflush(stdout);
            _exit(3);
        }
        for (i = 0; i < n; i++) {
            devui_posix_stats_t s = devui_posix_stats(devs[i]);
            ready += devui_posix_conn(devs[i])->state == DEVUI_CONN_READY;
            connects += s.connects;
            ready_events += s.ready;
            data_in += s.data_in;
        }
        if (t - last_print >= 1000u) {
            last_print = t;
            /* prontos_acumulados: every arrival at READY, so its growth per second is the shape of a reconnection */
            printf("t=%3us prontos=%u de %u tentativas=%u prontos_acumulados=%u dados_recebidos=%u\n",
                   (unsigned)((t - start) / 1000u), ready, n, connects, ready_events, data_in);
            fflush(stdout);
        }
        if (t - start >= (uint64_t)seconds * 1000u) {
            printf("fim: %u de %u prontos\n", ready, n);
            for (i = 0; i < n; i++) {
                devui_conn_stop(devui_posix_conn(devs[i]));
                devui_posix_free(devs[i]);
            }
            free(devs);
            free(bundle);
            return ready == n ? 0 : 1;
        }
    }
}
