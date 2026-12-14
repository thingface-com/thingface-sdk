/* DevUIOta (arduino/src/DevUIOta.cpp, T42.2 and T43.2) on the PC, against a devui_ota_begin of the test: the portal's
 * hex becomes the ring devui_ota_begin gets, and what is not a key never reaches it.
 *
 *   - a key in either case, the bytes as the hex says, the hooks and the options kept, the options' own keys replaced;
 *   - refused before devui_ota_begin (ESP_ERR_INVALID_ARG, said on the serial): 63 or 65 characters, a character that
 *     is not hex, only zeros, NULL, no key or more than 4, a key twice in the ring;
 *   - once devui_ota_begin took the ring, a second begin is refused and the ring under the engine never changes; a
 *     begin that devui_ota_begin refused leaves the next one free. */

#include "DevUIOta.h"

#include <Arduino.h>
#include <esp_log.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                             \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

struct {
    int calls;
    devui_ota_options_t opt;
    uint8_t ring[DEVUI_FW_KEYS_MAX][32]; /* a copy of what opt.keys pointed to, at the call */
    esp_err_t answer;
} fake;

const char *K1 = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"; /* RFC 8032, test 1 */
const char *K2 = "3D4017C3E843895A92B70AA74D1B7EBC9C982CCF2EC4968CC0CD55F12AF4660C"; /* test 2, upper case */
const uint8_t K1_BYTES[4] = {0xd7, 0x5a, 0x98, 0x01};
const uint8_t K2_LAST[2] = {0x66, 0x0c};

int on_offer(void *, const devui_fw_offer_t *, uint32_t *)
{
    return DEVUI_OTA_ACCEPT;
}

} // namespace

/* --- the stubs the shell reaches --------------------------------------------------------------------------------- */

SerialStub Serial;
void SerialStub::begin(unsigned long b)
{
    baud = b;
    begins++;
}
SerialStub::operator bool() const
{
    return begins > 0;
}
int SerialStub::printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    out += buf;
    return n;
}
void esp_log_level_set(const char *, esp_log_level_t)
{
}

extern "C" esp_err_t devui_ota_begin(const devui_ota_options_t *opt)
{
    fake.calls++;
    fake.opt = *opt;
    if (opt->keys != nullptr && opt->n_keys <= DEVUI_FW_KEYS_MAX) {
        std::memcpy(fake.ring, opt->keys, (size_t)opt->n_keys * 32u);
    }
    return fake.answer;
}

extern "C" esp_err_t devui_ota_restart_now(void)
{
    return ESP_ERR_INVALID_STATE;
}

extern "C" devui_ota_phase_t devui_ota_state(void)
{
    return DEVUI_OTA_IDLE;
}

devui_ota_progress_t fake_progress;
int progress_calls;

extern "C" void devui_ota_progress(devui_ota_progress_t *out)
{
    progress_calls++;
    *out = fake_progress;
}

namespace {

void test_parse()
{
    uint8_t k[32];
    CHECK(DevUIOtaClass::parseKey(K1, k) && std::memcmp(k, K1_BYTES, 4) == 0 && k[31] == 0x1a);
    CHECK(DevUIOtaClass::parseKey(K2, k) && k[0] == 0x3d && std::memcmp(k + 30, K2_LAST, 2) == 0);
    std::string s(K1);
    CHECK(!DevUIOtaClass::parseKey(s.substr(0, 63).c_str(), k));
    CHECK(!DevUIOtaClass::parseKey((s + "0").c_str(), k));
    std::string g = s;
    g[10] = 'g';
    CHECK(!DevUIOtaClass::parseKey(g.c_str(), k));
    CHECK(!DevUIOtaClass::parseKey(std::string(64, '0').c_str(), k));
    CHECK(!DevUIOtaClass::parseKey(nullptr, k));
    CHECK(!DevUIOtaClass::parseKey("", k));
}

void test_refused_before()
{
    std::string s63 = std::string(K1).substr(0, 63);
    const char *bad[] = {"", "zz", s63.c_str()};
    std::string zeros(64, '0');
    fake = {};
    for (const char *b : bad) {
        CHECK(DevUIOta.begin(b) == ESP_ERR_INVALID_ARG);
    }
    CHECK(DevUIOta.begin(zeros.c_str()) == ESP_ERR_INVALID_ARG);
    const char *twice[] = {K1, K2, K1};
    CHECK(DevUIOta.begin(twice, 3) == ESP_ERR_INVALID_ARG);
    const char *five[] = {K1, K2, K1, K2, K1};
    CHECK(DevUIOta.begin(five, 5) == ESP_ERR_INVALID_ARG);
    CHECK(DevUIOta.begin((const char *const *)nullptr, 1) == ESP_ERR_INVALID_ARG);
    CHECK(DevUIOta.begin(twice, 0) == ESP_ERR_INVALID_ARG);
    CHECK(fake.calls == 0);
    CHECK(Serial.out.find("não é uma chave pública") != std::string::npos);
    CHECK(Serial.out.find("repete uma chave anterior") != std::string::npos);
}

void test_ring_and_once()
{
    fake = {};
    fake.answer = ESP_ERR_NOT_FOUND; /* the table with no OTA slot: refused by devui_ota_begin */
    CHECK(DevUIOta.begin(K1) == ESP_ERR_NOT_FOUND && fake.calls == 1);
    /* that one did not take the ring: the next begin is free */
    fake.answer = ESP_OK;
    devui_ota_options_t opt = {};
    static const uint8_t other[1][32] = {{1}};
    opt.keys = other; /* replaced by the hex's */
    opt.n_keys = 1;
    opt.window = 2016;
    opt.channel_only = true;
    opt.confirm_ms = 1234;
    opt.hooks.on_offer = on_offer;
    const char *ring[] = {K1, K2};
    CHECK(DevUIOta.begin(ring, 2, &opt) == ESP_OK && fake.calls == 2);
    CHECK(fake.opt.n_keys == 2 && fake.opt.keys != other);
    CHECK(std::memcmp(fake.ring[0], K1_BYTES, 4) == 0 && fake.ring[1][0] == 0x3d);
    CHECK(fake.opt.window == 2016u && fake.opt.confirm_ms == 1234u && fake.opt.hooks.on_offer == on_offer);
    CHECK(fake.opt.channel_only); /* 0.5.0: the channel mode only reaches devui_ota_begin */
    /* the engine keeps the pointer: a second begin is refused, and the ring under it is the same */
    const uint8_t(*kept)[32] = fake.opt.keys;
    uint8_t before[32];
    std::memcpy(before, kept[0], 32);
    CHECK(DevUIOta.begin(K2) == ESP_ERR_INVALID_STATE && fake.calls == 2);
    CHECK(std::memcmp(kept[0], before, 32) == 0);
}

/* 1.2.0: progress() and percent() hand over what devui_ota_progress fills, field for field */
void test_progress()
{
    fake_progress.phase = DEVUI_OTA_DOWNLOADING;
    fake_progress.release = 7;
    fake_progress.received = 1580;
    fake_progress.total = 3160;
    fake_progress.percent = 50;
    devui_ota_progress_t p = DevUIOta.progress();
    CHECK(progress_calls == 1 && p.phase == DEVUI_OTA_DOWNLOADING && p.release == 7u && p.received == 1580u &&
          p.total == 3160u && p.percent == 50u);
    fake_progress.percent = 73;
    CHECK(DevUIOta.percent() == 73u && progress_calls == 2);
}

} // namespace

int main()
{
    test_parse();
    test_refused_before();
    test_ring_and_once();
    test_progress();
    if (failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
