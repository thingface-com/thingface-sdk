/* devui_ota on the ESP8266 (T43.2; D-OTA13 to D-OTA16): the platform of the core's engine (core/src/devui_ota_engine.c)
 * over the Arduino core 3.1.2's Updater, in the channel mode only (D-OTA14: the bytes come by FW_CHUNK over the SDK's
 * own connection, asked for by FW_WANT; no second TLS session, which this heap does not hold). The same API as the
 * ESP-IDF's component (devui_ota.h: devui_ota_begin, devui_ota_restart_now, devui_ota_state). One thread: the engine
 * runs in the SDK's turn, in the sketch's thread (devui_esp8266.cpp), so no lock.
 *
 * What it guarantees, and what it cannot (§5 of the proposal, "ESP8266"):
 *   - before the first byte written, the envelope's header: the Ed25519 of a key of the ring (Monocypher, the same as
 *     the ESP-IDF's, on the port's stack, the 3 KB of a connection that is up, not loop()'s 4 KB), the chip 0x8266, the floor of security_version
 *     kept in the SDK's sector of the flash (0x3FA000; the identity's sector, which no OTA reaches), the size against
 *     the free space and the image's first byte; a wrong one never calls Update.begin;
 *   - the image goes to the Updater as it comes (Update.write), its SHA-256 by stream; at the end the copy is read back
 *     from the flash (ESP.flashRead), with the byte 2 the Updater rewrote given back, its SHA-256 checked against the
 *     header and the Ed25519 once more, all BEFORE Update.end(): without the end, the eboot copies nothing, and a
 *     failure leaves the board as it was (the Updater dropped without staging: abort);
 *   - the layout 4m3m (and 2m1m) has no free space of its own: FW_SPACE 0, and the offer is refused with "espaco";
 *   - a drop of the connection in the middle resumes from the offset (the engine's FW_WANT at the next HELLO_ACK), the
 *     Updater still open; a restart in the middle is falhou, interrompido (the mark ota_em_curso) at the next boot;
 *   - after Update.end() and the restart, the eboot copies the new image over the old one: there is no way back. The
 *     new image is aplicada at its first HELLO_ACK (the engine's no_way_back): it has to keep the SDK up, since only it
 *     brings the next OTA. The FW_CAPS says CHANNEL and no ROLLBACK, and the portal marks the board "sem volta
 *     automática" and asks for a pilot board first (D-OTA15). */

#if defined(ARDUINO_ARCH_ESP8266)

#include <Arduino.h>
#include <Updater.h>
#include <bearssl/bearssl.h>
#include <flash_hal.h>

#include <string.h>

#include "devui_8266_ota.h"
#include "devui/devui_ota.h"

namespace {

/* the Updater's errors go in the FW_DETAIL as this base plus UPDATE_ERROR_* (Updater.h), so a reader tells them from a
 * flash's code */
constexpr int32_t E_UPDATER = 0x8200;
constexpr int32_t E_STATE = 0x8100;     /* a call out of order (no slot open, a second begin) */
constexpr int32_t E_NOT_FINISHED = 0x8101;
constexpr int32_t E_HEADER = 0x8102;    /* the copy's first word is not an app's for this chip (Updater's _verifyEnd) */
constexpr int32_t E_READ = 0x8103;
constexpr uint32_t WINDOW = 4032u;      /* four pieces of 1,008 B (1,024 of MAX_RX_FRAME less 16): through the
                                         * production on 16/11 (B45), 57 s for 473 KB against 99 s with one, and
                                         * ~1.2 KB more heap at the lowest (11,088 B against 12,256 B) */

struct {
    bool started;
    devui_ota_t eng;
    devui_hal_t hal;
    bool open;          /* Update.begin ran, and neither its end nor an abort */
    bool promoted;      /* Update.end staged the image for the eboot in this run */
    uint32_t start;     /* where the Updater writes: the copy's offset in the flash */
    uint32_t size;
    uint32_t written;
    uint8_t mode_byte;  /* the image's byte 2 as it came (the Updater rewrites it in the flash) */
    br_sha256_context sha;
} o;

uint32_t fs_start()
{
    return (uint32_t)FS_start - 0x40200000u;
}

/* ESP.flashRead of any length into any buffer, 4-byte reads underneath */
bool flash_read(uint32_t addr, void *buf, size_t n)
{
    return ESP.flashRead(addr, (uint8_t *)buf, n);
}

/* the identity of the sketch at base (devui_8266_ota.h, image_extent): the SHA-256 of its bytes in the flash */
bool identity(uint32_t base, uint32_t limit, uint8_t out[32])
{
    uint32_t n = devui8266::image_extent(flash_read, base, limit);
    uint8_t buf[256] __attribute__((aligned(4)));
    br_sha256_context h;
    if (n == 0) {
        return false;
    }
    br_sha256_init(&h);
    for (uint32_t at = 0; at < n; at += sizeof buf) {
        uint32_t k = n - at < sizeof buf ? n - at : (uint32_t)sizeof buf;
        if (!flash_read(base + at, buf, k)) {
            return false;
        }
        br_sha256_update(&h, buf, k);
        if ((at & 0xFFFFu) == 0u) {
            yield(); /* ~0.5 s for 400 KB at 160 MHz (T37.4): the Wi-Fi and the watchdog meanwhile */
        }
    }
    br_sha256_out(&h, out);
    return true;
}

/* the Updater dropped with nothing staged: end(false) of an update not finished resets it (Updater.cpp, end: the
 * premature end). One finished (every byte written, not promoted: a check after the end failed) would be staged by that
 * same end, so it gets an error first: a byte past its size is UPDATE_ERROR_SPACE (Updater.cpp, write), and an end with
 * an error resets it with no command to the eboot. */
void drop()
{
    if (!o.open) {
        return;
    }
    if (Update.isFinished()) {
        uint8_t one = 0xFF;
        (void)Update.write(&one, 1);
    }
    (void)Update.end(false);
    o.open = false;
}

/* --- the platform (devui_ota_port_t) -------------------------------------------------------------------------------- */

void p_state(void *ctx, devui_ota_platform_t *out)
{
    (void)ctx;
    memset(out, 0, sizeof *out);
    out->rollback = false; /* the eboot copies over the old image: nothing to go back to */
    out->promoted = o.promoted;
    out->space = devui8266::ota_space(fs_start(), ESP.getSketchSize());
    /* no partition table: FW_PARTITION absent */
}

int32_t p_begin(void *ctx, uint32_t size)
{
    (void)ctx;
    if (o.open || o.promoted || Update.isRunning()) {
        return E_STATE; /* one writer of the free space (lesson 5); an app's own Update in progress too */
    }
    if (size > devui8266::ota_space(fs_start(), ESP.getSketchSize())) {
        return E_UPDATER + UPDATE_ERROR_SPACE;
    }
    if (!Update.begin(size, U_FLASH)) {
        int32_t e = E_UPDATER + (int32_t)Update.getError();
        Update.clearError();
        return e;
    }
    o.open = true;
    o.start = devui8266::ota_start(fs_start(), size);
    o.size = size;
    o.written = 0;
    return 0;
}

int32_t p_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    if (!o.open) {
        return E_STATE;
    }
    if (o.written <= devui8266::OTA_FLASH_MODE_AT && devui8266::OTA_FLASH_MODE_AT < o.written + n) {
        o.mode_byte = d[devui8266::OTA_FLASH_MODE_AT - o.written];
    }
    /* Updater::write copies from data and never writes it (its parameter is not const) */
    if (Update.write(const_cast<uint8_t *>(d), n) != n) {
        return E_UPDATER + (int32_t)Update.getError();
    }
    o.written += (uint32_t)n;
    return 0;
}

/* The end of the stream, not Update.end(): the Updater wrote its last buffer when the last byte came (Updater.cpp,
 * write: _bufferLen == remaining()). Here what its end would refuse is refused first (_verifyEnd: the first byte 0xE9
 * and, without FLASH_MAP_SUPPORT, the flash size of the image's header within the chip's), so the promotion fails only
 * on the flash itself. */
int32_t p_end(void *ctx)
{
    uint8_t h[4] __attribute__((aligned(4)));
    (void)ctx;
    if (!o.open) {
        return E_STATE;
    }
    if (!Update.isFinished() || Update.hasError() || o.written != o.size) {
        return E_NOT_FINISHED;
    }
    if (!ESP.flashRead(o.start, (uint32_t *)h, sizeof h) || h[0] != 0xE9u) {
        return E_HEADER;
    }
#if !FLASH_MAP_SUPPORT
    if (ESP.magicFlashChipSize((h[3] & 0xF0u) >> 4) > ESP.getFlashChipRealSize()) {
        return E_HEADER;
    }
#endif
    return 0;
}

void p_abort(void *ctx)
{
    (void)ctx;
    drop();
}

/* the copy read back from the flash, as the image came: the byte 2 given back (finding 1 of the T37.4) */
int32_t p_read(void *ctx, uint32_t off, uint8_t *buf, size_t n)
{
    (void)ctx;
    if (o.size == 0 || off + n > o.size) {
        return E_STATE;
    }
    if (!ESP.flashRead(o.start + off, buf, n)) {
        return E_READ;
    }
    devui8266::restore_flash_mode(off, buf, n, o.mode_byte);
    return 0;
}

/* The promotion: Update.end(), which writes the eboot's command (the copy at the next restart). Only after the checks
 * after the end passed (the engine's promote). */
int32_t p_set_boot(void *ctx)
{
    (void)ctx;
    if (!o.open) {
        return E_STATE;
    }
    o.open = false;
    if (!Update.end(false)) {
        int32_t e = E_UPDATER + (int32_t)Update.getError();
        Update.clearError();
        return e;
    }
    o.promoted = true;
    return 0;
}

int32_t p_mark_valid(void *ctx)
{
    (void)ctx;
    return 0; /* nothing to mark: the eboot already copied */
}

int32_t p_revert(void *ctx)
{
    (void)ctx;
    return E_STATE; /* never called with no_way_back; and there is nothing to go back to */
}

void p_restart(void *ctx)
{
    (void)ctx;
    if (devui8266::restart_waits()) {
        return; /* the history first: the port restarts the board */
    }
    ESP.restart();
}

bool p_running_id(void *ctx, uint8_t out[32])
{
    (void)ctx;
    return identity(0, devui8266::OTA_SKETCH_AREA, out);
}

/* the copy, raw (byte 2 as the Updater wrote it): the eboot copies it as it is, so this is the running image's
 * identity after the restart */
bool p_slot_id(void *ctx, uint8_t out[32])
{
    (void)ctx;
    return o.size != 0 && identity(o.start, o.size, out);
}

void p_hash_begin(void *ctx)
{
    (void)ctx;
    br_sha256_init(&o.sha);
}

void p_hash_update(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    br_sha256_update(&o.sha, d, n);
}

void p_hash_end(void *ctx, uint8_t out[32])
{
    (void)ctx;
    br_sha256_out(&o.sha, out);
}

} // namespace

extern "C" {

esp_err_t devui_ota_begin(const devui_ota_options_t *opt)
{
    devui_ota_config_t cfg;
    devui_ota_port_t port;
    if (o.started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (opt == nullptr || opt->keys == nullptr || opt->n_keys == 0u || opt->n_keys > DEVUI_FW_KEYS_MAX) {
        return ESP_ERR_INVALID_ARG; /* no sdkconfig here: the ring comes from the sketch (DevUIOta.begin, the hex) */
    }
    if (!devui8266::ota_hal(&o.hal)) {
        return ESP_ERR_NOT_SUPPORTED; /* a layout without the SDK's sector: devui_start refuses it too */
    }
    memset(&cfg, 0, sizeof cfg);
    cfg.keys = opt->keys;
    cfg.n_keys = opt->n_keys;
    cfg.chip = (uint16_t)DEVUI_FW_CHIP_ESP8266;
    cfg.modes = DEVUI_FW_CAP_CHANNEL; /* D-OTA14: the channel only */
    cfg.window = opt->window != 0u ? opt->window : WINDOW;
    cfg.stall_ms = opt->stall_ms; /* 1.23.0: 0, the engine's 30 s */
    cfg.no_way_back = true;
    memset(&port, 0, sizeof port);
    port.state = p_state;
    port.begin = p_begin;
    port.write = p_write;
    port.end = p_end;
    port.abort = p_abort;
    port.read = p_read;
    port.set_boot = p_set_boot;
    port.mark_valid = p_mark_valid;
    port.revert = p_revert;
    port.restart = p_restart;
    port.running_id = p_running_id;
    port.slot_id = p_slot_id;
    port.hash_begin = p_hash_begin;
    port.hash_update = p_hash_update;
    port.hash_end = p_hash_end;
    if (devui_ota_init(&o.eng, &o.hal, &cfg, &port, &opt->hooks) != DEVUI_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    devui8266::fw_hooks(devui_ota_conn_hooks(&o.eng));
    o.started = true;
    return ESP_OK;
}

esp_err_t devui_ota_restart_now(void)
{
    return o.started && devui_ota_restart(&o.eng) == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_STATE;
}

devui_ota_phase_t devui_ota_state(void)
{
    return o.started ? devui_ota_phase(&o.eng) : DEVUI_OTA_IDLE;
}

void devui_ota_progress(devui_ota_progress_t *out)
{
    if (out == NULL) {
        return;
    }
    if (!o.started) {
        memset(out, 0, sizeof *out);
        return;
    }
    devui_ota_read_progress(&o.eng, out);
}

} // extern "C"

#else
typedef int devui_8266_ota_not_here; /* a translation unit may not be empty */
#endif
