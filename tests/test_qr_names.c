/* devui_qr beside another copy of the same encoder (18/12/2026): LVGL's lv_qrcode carries Project Nayuki's
 * qrcodegen with its global names, and the SDK 1.18.0, which exported the same names from its own copy, made a firmware
 * with LVGL and DevUIWifi fail to link ("multiple definition of qrcodegen_getSize"). This program is linked with
 * devui_qr.c AND a second copy of qrcodegen.c under its own names (tests/CMakeLists.txt, test_qr_names): the build
 * itself is the check (with the SDK's copy under the original names, it does not link), and the run checks that both
 * copies give the same code for the same text. */

#include <stdint.h>

#include "devui_qr.h"
#include "devui_test.h"
#include "qrcodegen/qrcodegen.h" /* the other copy, as LVGL's: its own names */

static const char TEXT[] = "WIFI:T:WPA;S:Horas-3F2A;P:H7KX2QNM;;";

int main(void)
{
    static uint8_t sdk[DEVUI_QR_BUF_LEN(DEVUI_QR_MAX_VERSION)], sdk_tmp[DEVUI_QR_BUF_LEN(DEVUI_QR_MAX_VERSION)];
    static uint8_t other[qrcodegen_BUFFER_LEN_MAX], other_tmp[qrcodegen_BUFFER_LEN_MAX];
    int side = devui_qr_encode(TEXT, sdk, sdk_tmp, DEVUI_QR_MAX_VERSION);
    CHECK(side == 29);
    CHECK(qrcodegen_encodeText(TEXT, other_tmp, other, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN,
                               DEVUI_QR_MAX_VERSION, qrcodegen_Mask_AUTO, true));
    CHECK(qrcodegen_getSize(other) == side);
    int differ = 0;
    for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
            differ += devui_qr_module(sdk, x, y) != qrcodegen_getModule(other, x, y);
        }
    }
    CHECK(differ == 0);
    return TEST_RESULT();
}
