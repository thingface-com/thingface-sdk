/* devui_file: the board sends a file to the cloud (spec §13n; proposal 2026-12-06-arquivos-do-dispositivo). An optional
 * component beside devui, as devui_ota: an app without it builds and runs as before.
 *
 * The file (up to 100 MiB) goes in parts, by HTTPS, straight to the storage; the cloud keeps it 30 days, and whoever
 * opens the device downloads it from the device's page or from the device's own UI (the lib's `s.files`). The requests
 * go through the connection the SDK already has (devui_db_request with the `file_*` operations); the bytes never go
 * through it, so they neither spend the month's allowance nor wait behind the app's messages.
 *
 * It resumes. The cloud is who knows what has arrived: after a connection that dropped, a restart or a power cut, the
 * app calls devui_file_send again with the same name, size and type, and only the parts that are missing go (at worst
 * one part, 5 MiB, goes twice). The board keeps nothing of the upload. An upload left alone for 24 h starts over.
 *
 * Needs: an owner (a board in limbo is refused), the cloud's connection up (devui_start and DEVUI_EV_ONLINE), the
 * ESP-IDF's bundle of CAs (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) with the P-384 curve on (the storage's roots, as the
 * OTA's download), and memory for a second TLS session while a part goes. */
#ifndef DEVUI_FILE_H
#define DEVUI_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The largest file the cloud takes (100 MiB); a larger one is refused before anything is sent. */
#define DEVUI_FILE_MAX_SIZE (100u * 1024u * 1024u)
/* The longest name, in bytes of UTF-8 (the cloud's own rule is 128 characters). */
#define DEVUI_FILE_NAME_MAX 255u

/* What devui_file_send gives back. The values are fixed: a later version only adds. */
typedef enum {
    DEVUI_FILE_OK = 0,            /* the cloud has the whole file: result->id and result->expires say which and until when */
    DEVUI_FILE_ERR_ARG = 1,       /* the request is out of shape: no name, a control character or a slash in it, no size,
                                   * no read; nothing was sent */
    DEVUI_FILE_ERR_TOO_LARGE = 2, /* above DEVUI_FILE_MAX_SIZE (or the cloud's own ceiling) */
    DEVUI_FILE_ERR_BUSY = 3,      /* another devui_file_send is running: one at a time */
    DEVUI_FILE_ERR_NO_MEM = 4,    /* no memory for the buffers (about 6 KB besides the TLS session's) */
    DEVUI_FILE_ERR_READ = 5,      /* the app's read said it failed: the upload stays in the cloud and resumes */
    DEVUI_FILE_ERR_CANCELLED = 6, /* the app's cancel said stop: the upload stays in the cloud and resumes */
    DEVUI_FILE_ERR_OFFLINE = 7,   /* no cloud through the whole of patience_s: call again later, it resumes */
    DEVUI_FILE_ERR_NETWORK = 8,   /* the storage took no part through the whole of patience_s: call again, it resumes */
    DEVUI_FILE_ERR_FORBIDDEN = 9, /* the board has no owner */
    DEVUI_FILE_ERR_QUOTA = 10,    /* the plan's storage of files is full: the owner deletes files or changes the plan */
    DEVUI_FILE_ERR_LIMIT = 11,    /* the day's uploads of this board are used up: result->retry_after_ms says when */
    DEVUI_FILE_ERR_REFUSED = 12,  /* the cloud refused the request another way (result->cloud is its DEVUI_DB_* status):
                                   * a cloud older than this feature answers so */
    DEVUI_FILE_ERR_PROTOCOL = 13  /* an answer of the cloud this version cannot read */
} devui_file_err_t;

/* What to send. The file is read through `read`, in order, in pieces of at most CONFIG_DEVUI_FILE_BUF bytes; it is
 * never whole in the RAM. */
typedef struct {
    const char *name; /* the name the person sees and downloads it by: 1 to 128 characters, no slash, no control
                       * character, neither "." nor ".." */
    const char *type; /* the media type ("text/csv"); NULL: application/octet-stream. The download is always an
                       * attachment, whatever the type */
    uint32_t size;    /* the file's bytes, known before it starts: 1 to DEVUI_FILE_MAX_SIZE */
    /* Fills buf with the len bytes of the file from offset on (offset + len never passes size). 0: done; anything
     * else: failed (DEVUI_FILE_ERR_READ). To resume, the file must be readable again from any offset. Runs in the
     * task that called devui_file_send. */
    int (*read)(void *ctx, uint32_t offset, uint8_t *buf, size_t len);
    /* Optional. Asked between pieces: true stops the upload where it is (DEVUI_FILE_ERR_CANCELLED). */
    bool (*cancel)(void *ctx);
    /* Optional. sent: the bytes the cloud already has, counted by whole parts, from 0 (or from what a resumed upload
     * already had) to total. */
    void (*progress)(void *ctx, uint32_t sent, uint32_t total);
    void *ctx;
    /* How long a step may fail in a row (no cloud, the storage out of reach) before devui_file_send gives up, in
     * seconds; every part that arrives starts the count again. 0: 120 s. UINT32_MAX: never gives up. */
    uint32_t patience_s;
    /* true: the file's SHA-256 is not computed nor declared to the cloud. A resumed upload then reads only the parts
     * it sends; with the hash (the default), it reads the whole file again to compute it. */
    bool no_hash;
    /* Optional (since 1.16.0). For a progress bar that moves inside a part: called after each piece handed to the
     * storage, with sent = the bytes of the whole parts the cloud has plus those of the part on its way. The part on
     * its way is not kept yet: when it fails and goes again, sent goes back to where that part began. What the cloud
     * keeps is what `progress` says. */
    void (*sending)(void *ctx, uint32_t sent, uint32_t total);
} devui_file_send_t;

typedef struct {
    char id[25];             /* the cloud's id of the file (24 hex digits), set as soon as the upload starts */
    char expires[21];        /* DEVUI_FILE_OK: until when it is kept, ISO 8601 in UTC ("2027-01-05T10:00:05Z") */
    bool resumed;            /* the cloud already had part of this file from an earlier call */
    uint8_t cloud;           /* the DEVUI_DB_* status of the cloud's last answer */
    uint32_t retry_after_ms; /* DEVUI_FILE_ERR_LIMIT: the wait the cloud asks for */
    int http_status;         /* DEVUI_FILE_ERR_NETWORK: the storage's last HTTP status (0: no answer) */
} devui_file_result_t;

/* Sends the file and returns when the cloud has it whole, or with the reason it does not. It blocks: call it from a
 * task of the app's with at least 8 KB of stack (never from one of the SDK's callbacks, which run in the SDK's task).
 * result may be NULL. One at a time: a second call while one runs is DEVUI_FILE_ERR_BUSY. */
devui_file_err_t devui_file_send(const devui_file_send_t *f, devui_file_result_t *result);

/* The name of a result ("ok", "quota", "network"...), for a log. */
const char *devui_file_err_name(devui_file_err_t e);

#ifdef __cplusplus
}
#endif

#endif
