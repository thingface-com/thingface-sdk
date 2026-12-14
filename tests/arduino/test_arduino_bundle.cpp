/* F2 T11.2: the devui_bundle.h of the Arduino, written by `devui pack` (tools/devui_pack.py --arduino) from tests/web,
 * against the ESP-IDF path for the same folder (devui_add_bundle, the C arrays devui_bundle and devui_manifest):
 *   - the same container and the same manifest, byte for byte, so the same BUNDLE_HASH on both paths (the SDK hashes
 *     what it embeds, at boot);
 *   - the header included by two .cpp (this file and bundle_a.cpp) is one object in the program, not one copy per
 *     .cpp: the finding of T11.1's review (static arrays went twice to the flash). With static arrays the addresses
 *     differ, and this test fails;
 *   - DEVUI_BUNDLE carries the arrays and their sizes (the manifest is text: its NUL is not the manifest's);
 *   - the manifest names the container (the SDK's devui_manifest_names, what DevUI.begin checks at boot), and the same
 *     manifest with one digit of its hash edited by hand does not. */

#include "devui_bundle.h"

#include "devui/devui_conn.h"
extern "C" {
#include "sha256.h"
}

#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
extern const unsigned char devui_bundle[];
extern const unsigned long devui_bundle_size;
extern const unsigned char devui_manifest[];
extern const unsigned long devui_manifest_size;
}

const unsigned char *bundle_a_data();
const unsigned char *bundle_a_manifest();
DevUIBundle bundle_a_ui();

static int failures;

#define CHECK(cond) check((cond), #cond, __LINE__)
static void check(bool cond, const char *what, int line)
{
    std::printf("%s  linha %d: %s\n", cond ? "ok     " : "FALHOU ", line, what);
    if (!cond) {
        failures++;
    }
}

int main()
{
    /* the same bytes as the ESP-IDF path */
    CHECK(sizeof devui_bundle_data == devui_bundle_size);
    CHECK(std::memcmp(devui_bundle_data, devui_bundle, devui_bundle_size) == 0);
    CHECK(sizeof devui_manifest_data - 1 == devui_manifest_size);
    CHECK(std::memcmp(devui_manifest_data, devui_manifest, devui_manifest_size) == 0);
    CHECK(std::memcmp(devui_bundle_data, "DVU1", 4) == 0);

    /* one object for the two translation units */
    CHECK(bundle_a_data() == devui_bundle_data);
    CHECK(bundle_a_manifest() == devui_manifest_data);

    DevUIBundle ui = DEVUI_BUNDLE;
    DevUIBundle other = bundle_a_ui();
    CHECK(ui.bundle == devui_bundle_data && ui.bundle_size == sizeof devui_bundle_data);
    CHECK(ui.manifest == devui_manifest_data && ui.manifest_size == sizeof devui_manifest_data - 1);
    CHECK(other.bundle == ui.bundle && other.manifest == ui.manifest);

    /* the SDK's check at boot (F2 T11.2): the pair passes; a digit of the hash edited by hand in the header does not */
    uint8_t h[32];
    test_sha256(ui.bundle, ui.bundle_size, h);
    CHECK(devui_manifest_names(ui.manifest, ui.manifest_size, h));
    std::vector<uint8_t> edited(ui.manifest, ui.manifest + ui.manifest_size);
    const char key[] = "\"container_sha256\":\"";
    const char *at = std::strstr(reinterpret_cast<const char *>(devui_manifest_data), key);
    CHECK(at != nullptr);
    if (at != nullptr) {
        size_t digit = static_cast<size_t>(at - reinterpret_cast<const char *>(devui_manifest_data)) + sizeof key + 5;
        edited[digit] = edited[digit] == '0' ? '1' : '0';
        CHECK(!devui_manifest_names(edited.data(), edited.size(), h));
    }

    if (failures == 0) {
        std::printf("tudo certo\n");
        return 0;
    }
    std::printf("%d falhas\n", failures);
    return 1;
}
