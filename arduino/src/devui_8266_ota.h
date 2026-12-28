#ifndef DEVUI_8266_OTA_H
#define DEVUI_8266_OTA_H

/* The firmware update on the ESP8266 (T43.2, D-OTA13 to D-OTA16): what devui_8266_ota.cpp needs that does not touch the
 * chip, apart so the PC runs it (tests/arduino/test_ota8266.cpp), and the seam between that file and the port
 * (devui_esp8266.cpp). The core's Updater (3.1.2) writes the new sketch in the free space below the file system,
 * [FS_start - size, FS_start), and the eboot copies it to 0x0 at the next restart; the port's own sector (0x3FA000)
 * and the file system are out of its reach (devui_esp8266.cpp, storage).
 *
 *   - ota_space: FW_SPACE, the bytes of image the free space holds (the Updater's rule), 0 in a layout whose file
 *     system starts where the sketch's 1 MB ends (4m3m, 2m1m: the proposal's refusal, "espaco");
 *   - restore_flash_mode: the Updater rewrites the image's byte 2 (the flash mode) with the chip's when they differ, as
 *     esptool does (Updater.cpp, _writeBuffer); the copy read back from the flash gives the image's SHA-256 only with
 *     that byte given back (finding 1 of the T37.4: 0 of 24 raw, 24 of 24 with it);
 *   - image_extent: the size of a sketch in the flash, by the core's own rule (EspClass::getSketchSize: the app's
 *     header at APP_START_OFFSET and its segments), for the identity of the image running and of the copy (lesson 9 of
 *     the proposal: a board flashed by cable after an OTA). The eboot copies the bytes as they are, byte 2 included, so
 *     both identities hash the flash raw. */

#include <stddef.h>
#include <stdint.h>

namespace devui8266 {

constexpr uint32_t OTA_SECTOR = 4096u;
/* the sketch at its largest: irom0 ends at 0x100000 (the core's layouts of 4 MB; devui_esp8266.cpp, storage) */
constexpr uint32_t OTA_SKETCH_MAX = 1044464u;
/* the end of the sketch's area: a file system that starts here or below leaves the OTA no space of its own */
constexpr uint32_t OTA_SKETCH_AREA = 0x100000u;
constexpr uint32_t OTA_APP_START = 0x1000u; /* APP_START_OFFSET (tools/sdk/include/spi_flash_geometry.h) */
constexpr uint8_t OTA_FLASH_MODE_AT = 2u;   /* the image's byte the Updater rewrites (FLASH_MODE_OFFSET) */

inline uint32_t sector_up(uint32_t n)
{
    return (n + OTA_SECTOR - 1u) & ~(OTA_SECTOR - 1u);
}

/* FW_SPACE (spec §13m.1): fs_start is the file system's start as an offset of the flash (FS_start - 0x40200000), sketch
 * the running sketch's size (ESP.getSketchSize). The Updater writes the new image rounded to a sector right below the
 * file system and refuses when it would reach the running sketch rounded to a sector (Update.begin, U_FLASH): so the
 * room is fs_start - sector_up(sketch), and never more than a sketch can be. 0 when the file system starts at or below
 * the sketch's area end (4m3m, 2m1m), where the copy would share the sketch's own MB: refused by the proposal (§5,
 * "ESP8266", the layouts) with "espaco". */
inline uint32_t ota_space(uint32_t fs_start, uint32_t sketch)
{
    uint32_t used = sector_up(sketch);
    if (fs_start <= OTA_SKETCH_AREA || used >= fs_start) {
        return 0;
    }
    uint32_t room = fs_start - used;
    return room < OTA_SKETCH_MAX ? room : OTA_SKETCH_MAX;
}

/* Where Update.begin(size) writes: the same arithmetic as the Updater's (U_FLASH), so the port reads back what it
 * wrote. 0 when it would not fit (the Updater refuses too). */
inline uint32_t ota_start(uint32_t fs_start, uint32_t size)
{
    uint32_t rounded = sector_up(size);
    return fs_start > rounded ? fs_start - rounded : 0u;
}

/* n bytes read back from offset off of the copy: the byte 2 given back to what the image had (orig) */
inline void restore_flash_mode(uint32_t off, uint8_t *buf, size_t n, uint8_t orig)
{
    if (off <= OTA_FLASH_MODE_AT && OTA_FLASH_MODE_AT < off + n) {
        buf[OTA_FLASH_MODE_AT - off] = orig;
    }
}

/* The size of the sketch at base, by EspClass::getSketchSize's rule: the app's header (magic 0xE9, the number of
 * segments) at base + APP_START_OFFSET, each segment's header (address, size) and its bytes, then 16 B up and rounded
 * to 16. read(addr, buf, n) reads n bytes of the flash (n a multiple of 4). 0 when it does not read, is not an app, or
 * passes limit (garbage: never hash past what was written). */
template <typename R> uint32_t image_extent(R read, uint32_t base, uint32_t limit)
{
    uint8_t h[8];
    uint32_t pos = OTA_APP_START;
    if (!read(base + pos, h, sizeof h) || h[0] != 0xE9u || h[1] == 0u || h[1] > 16u) {
        return 0;
    }
    uint8_t segments = h[1];
    pos += 8u;
    for (uint8_t i = 0; i < segments; i++) {
        uint8_t s[8];
        if (pos + 8u > limit || !read(base + pos, s, sizeof s)) {
            return 0;
        }
        uint32_t size = (uint32_t)s[4] | (uint32_t)s[5] << 8 | (uint32_t)s[6] << 16 | (uint32_t)s[7] << 24;
        if (size > limit) {
            return 0;
        }
        pos += 8u + size; /* both at most limit: no overflow; the next turn's read and the end check it */
    }
    uint32_t end = (pos + 16u) & ~15u;
    return end <= limit ? end : 0u;
}

} // namespace devui8266

#if defined(ARDUINO_ARCH_ESP8266)
#include "devui/devui_conn.h"
#include "devui/devui_hal.h"

namespace devui8266 {
/* The port's side of the seam (devui_esp8266.cpp). ota_hal: the engine's HAL, the SDK's sector of the flash (opened
 * here; false in a layout without it, as devui_start refuses), the SHA-256 and the Ed25519 (Monocypher, on the port's
 * stack of 7 KB: devui_8266_stack.h), the clock and the log. fw_hooks: the connection's hooks of the next devui_start
 * (NULL: none). */
bool ota_hal(devui_hal_t *out);
void fw_hooks(const devui_conn_fw_t *fw);
/* Before the restart into the new image: true when a contract's samples (P95) still wait for the cloud. They go now, and
 * the port restarts the board by itself, within 5 s. False at once with no contract or nothing to wait for. */
bool restart_waits();
} // namespace devui8266
#endif

#endif /* DEVUI_8266_OTA_H */
