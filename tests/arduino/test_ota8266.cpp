/* The firmware update on the ESP8266 (arduino/src/devui_8266_ota.h, T43.2) on the PC: what the port computes without
 * the chip.
 *
 *   - FW_SPACE by flash layout, with the core 3.1.2's FS_start of each (eagle.flash.*.ld): 4m1m and 4m2m have room,
 *     capped at the largest sketch; 4m3m and 2m1m have none (their file system starts where the sketch's MB ends), so
 *     every offer is refused with "espaco" (the control of the task: with that rule off, 4m3m would get room);
 *   - where Update.begin writes (the Updater's own arithmetic: right below FS_start, rounded to a sector);
 *   - the byte 2 (the flash mode) the Updater rewrites, given back to the copy read back in any piece that holds it,
 *     and only there (finding 1 of the T37.4): the SHA-256 of the copy read back is the image's only with it;
 *   - the sketch's size by EspClass::getSketchSize's rule, on a fake flash with an eboot and an app of three segments:
 *     the identity of the running image and of the copy hash the same bytes; garbage gives 0, never a read past it. */

#include "devui_8266_ota.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace devui8266;

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                             \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

/* FS_start - 0x40200000 of the core 3.1.2's layouts (tools/sdk/ld/eagle.flash.*.ld) */
constexpr uint32_t FS_4M1M = 0x300000u, FS_4M2M = 0x200000u, FS_4M3M = 0x100000u, FS_2M1M = 0x100000u,
                   FS_2M512 = 0x180000u, FS_8M6M = 0x200000u;

void test_space()
{
    /* the portão's sketch (~460 KB) in 4m1m: room past the largest sketch, capped */
    CHECK(ota_space(FS_4M1M, 464667u) == OTA_SKETCH_MAX);
    /* 4m2m, the Arduino IDE's: 2 MB less the sketch rounded to a sector, capped too */
    CHECK(ota_space(FS_4M2M, 464667u) == OTA_SKETCH_MAX);
    CHECK(ota_space(FS_4M2M, 1044464u) == OTA_SKETCH_MAX); /* 2 MB less 1,044,480: still above the largest sketch */
    CHECK(ota_space(FS_2M512, 600000u) == FS_2M512 - sector_up(600000u));
    CHECK(ota_space(FS_8M6M, 400000u) == OTA_SKETCH_MAX);
    /* the control: 4m3m and 2m1m have no space of their own, whatever the sketch */
    CHECK(ota_space(FS_4M3M, 300000u) == 0u);
    CHECK(ota_space(FS_2M1M, 1000u) == 0u);
    /* a sketch that reaches the file system: none */
    CHECK(ota_space(0x101000u, 0x101000u) == 0u);
    /* what fits, by the Updater's rule (Update.begin, U_FLASH): the new image rounded down from FS_start never reaches
     * the running sketch rounded */
    for (uint32_t sketch : {300000u, 464667u, 700001u}) {
        uint32_t room = ota_space(FS_4M2M, sketch);
        CHECK(room % OTA_SECTOR == 0u || room == OTA_SKETCH_MAX);
        CHECK(ota_start(FS_4M2M, room) >= sector_up(sketch));
        CHECK(ota_start(FS_4M2M, room + OTA_SECTOR) < sector_up(sketch) || room == OTA_SKETCH_MAX);
    }
}

void test_start()
{
    /* the Updater's: FS_start less the image rounded to a sector */
    CHECK(ota_start(FS_4M1M, 409600u) == FS_4M1M - 409600u);
    CHECK(ota_start(FS_4M1M, 409601u) == FS_4M1M - 413696u);
    CHECK(ota_start(FS_4M1M, 1u) == FS_4M1M - OTA_SECTOR);
    CHECK(ota_start(OTA_SECTOR, OTA_SECTOR) == 0u);
}

void test_flash_mode()
{
    const uint8_t image[8] = {0xE9, 0x03, 0x00 /* QIO in the image */, 0x40, 1, 2, 3, 4};
    uint8_t flash[8];
    std::memcpy(flash, image, sizeof flash);
    flash[2] = 0x02; /* the Updater wrote the chip's DIO (Updater.cpp, _writeBuffer) */
    /* read back in pieces of every size and start: always the image's bytes */
    for (uint32_t piece = 1; piece <= 8; piece++) {
        uint8_t back[8];
        for (uint32_t off = 0; off < 8; off += piece) {
            uint32_t n = 8 - off < piece ? 8 - off : piece;
            std::memcpy(back + off, flash + off, n);
            restore_flash_mode(off, back + off, n, image[2]);
        }
        CHECK(std::memcmp(back, image, sizeof back) == 0);
    }
    /* and only the byte 2: a piece past it is left as it is */
    uint8_t tail[4] = {9, 9, 9, 9};
    restore_flash_mode(3, tail, sizeof tail, 0x77);
    CHECK(tail[0] == 9 && tail[1] == 9 && tail[2] == 9 && tail[3] == 9);
}

/* a fake flash: an eboot of 4 KB and an app at APP_START_OFFSET with its segments */
std::vector<uint8_t> flash;
uint32_t read_end; /* the furthest byte any read reached */

bool rd(uint32_t addr, void *buf, size_t n)
{
    if (addr + n > read_end) {
        read_end = (uint32_t)(addr + n);
    }
    if (addr + n > flash.size()) {
        return false;
    }
    std::memcpy(buf, flash.data() + addr, n);
    return true;
}

uint32_t put_app(uint32_t base, const std::vector<uint32_t> &segments)
{
    uint32_t pos = base + OTA_APP_START;
    flash.resize(pos + 8);
    flash[base] = 0xE9; /* the eboot's own header */
    flash[pos] = 0xE9;
    flash[pos + 1] = (uint8_t)segments.size();
    pos += 8;
    for (uint32_t size : segments) {
        flash.resize(pos + 8 + size, 0xA5);
        for (uint32_t i = 0; i < 4; i++) {
            flash[pos + 4 + i] = (uint8_t)(size >> (8 * i));
        }
        pos += 8 + size;
    }
    uint32_t end = ((pos - base) + 16u) & ~15u; /* the checksum and the padding of the core's rule */
    flash.resize(base + end, 0);
    return end;
}

void test_extent()
{
    flash.clear();
    uint32_t want = put_app(0, {0x3000u, 0x800u, 0x1234u});
    CHECK(image_extent(rd, 0, OTA_SKETCH_AREA) == want);
    /* the copy elsewhere (the free space): the same rule from its base */
    uint32_t base = 0x200000u;
    std::vector<uint8_t> first(flash.begin(), flash.begin() + want);
    flash.resize(base, 0xFF);
    flash.insert(flash.end(), first.begin(), first.end());
    CHECK(image_extent(rd, base, want) == want);
    /* garbage: not an app, a segment past the limit, a limit smaller than the sketch */
    flash[OTA_APP_START] = 0x00;
    CHECK(image_extent(rd, 0, OTA_SKETCH_AREA) == 0u);
    flash[OTA_APP_START] = 0xE9;
    CHECK(image_extent(rd, base, want - 16u) == 0u);
    flash[base + OTA_APP_START + 8 + 4 + 3] = 0x7F; /* a size of ~2 GB */
    CHECK(image_extent(rd, base, OTA_SKETCH_AREA) == 0u);
    /* a size that wraps the 32 bits back inside the limit: refused, never a small "sketch" */
    flash.clear();
    want = put_app(0, {0x3000u, 0x800u, 0x1234u});
    uint32_t last = OTA_APP_START + 8u + (8u + 0x3000u) + (8u + 0x800u); /* the third segment's header */
    uint32_t wrap = 0u - (last + 8u) + 0x100u;                           /* pos + 8 + size = 0x100 */
    for (uint32_t i = 0; i < 4; i++) {
        flash[last + 4 + i] = (uint8_t)(wrap >> (8 * i));
    }
    CHECK(image_extent(rd, 0, OTA_SKETCH_AREA) == 0u);
    /* never a read past the limit, even with the flash readable beyond it */
    flash.clear();
    want = put_app(0, {0x3000u, 0x800u, 0x1234u});
    flash.resize(OTA_SKETCH_AREA, 0);
    read_end = 0;
    uint32_t limit = OTA_APP_START + 8u + 8u + 0x3000u + 4u; /* inside the second segment's header */
    CHECK(image_extent(rd, 0, limit) == 0u);
    CHECK(read_end <= limit);
    /* a flash that does not read */
    flash.resize(OTA_APP_START + 4);
    CHECK(image_extent(rd, 0, OTA_SKETCH_AREA) == 0u);
}

} // namespace

int main()
{
    test_space();
    test_start();
    test_flash_mode();
    test_extent();
    if (failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
