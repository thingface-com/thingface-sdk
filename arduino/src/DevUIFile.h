#ifndef DEVUI_ARDUINO_DEVUI_FILE_H
#define DEVUI_ARDUINO_DEVUI_FILE_H

/* The board sends a file to the cloud, in the Arduino library (1.14.0; spec §13n): the SDK's devui_file
 * (devui/devui_file.h, the same function as the ESP-IDF component). ESP32 only: the ESP8266 has no memory for the
 * second TLS session the upload opens.
 *
 * The file (up to 100 MiB) goes in parts of 5 MiB, by HTTPS, straight to the storage; the cloud keeps it 30 days, and
 * whoever opens the device downloads it from the device's page ("Arquivos") or from the device's own UI (s.files). It
 * resumes: after a drop, a restart or a power cut, send it again with the same name and size, and only the parts that
 * are missing go.
 *
 *     #include <DevUI.h>
 *     #include <DevUIFile.h>
 *     #include <SD.h>
 *     File f = SD.open("/log.bin");
 *     devui_file_result_t r;
 *     devui_file_err_t e = DevUIFile.send(f, "log.bin", &r);   // blocks until the cloud has it
 *     if (e == DEVUI_FILE_OK) Serial.printf("na nuvem até %s\n", r.expires);
 *
 * send blocks until the cloud has the file or says why not (minutes, for a large one): call it from loop() or from a
 * task of the sketch with 8 KB of stack, never from one of the SDK's callbacks (they run in the SDK's task). */

#if !defined(ARDUINO_ARCH_ESP8266)

#include <FS.h>
#include <stddef.h>
#include <stdint.h>

#include "devui_arduino.h"
#include "devui/devui.h"
#include "devui/devui_file.h"

class DevUIFileClass {
public:
    /* devui_file_send as it is: the sketch's own read (devui/devui_file.h) */
    devui_file_err_t send(const devui_file_send_t &f, devui_file_result_t *result = nullptr);
    /* An open file of any FS (SD, LittleFS, SPIFFS): its size is taken now, and it is read by seek and read, from
     * any offset (so it resumes). type: the media type, or nullptr (application/octet-stream). patienceS: how long
     * nothing may go before it gives up (0: 120 s). progress: optional, the bytes the cloud already has. sending:
     * optional (since 1.16.0), the bytes handed to the storage, piece by piece, for a bar that moves inside a part
     * (it goes back to the part's start when a part goes again). */
    devui_file_err_t send(fs::File &file, const char *name, devui_file_result_t *result = nullptr,
                          const char *type = nullptr, uint32_t patienceS = 0,
                          void (*progress)(uint32_t sent, uint32_t total) = nullptr,
                          void (*sending)(uint32_t sent, uint32_t total) = nullptr);
    /* devui_file_err_name: "ok", "quota", "network"... */
    static const char *errName(devui_file_err_t e);
};

extern DevUIFileClass DevUIFile;

#endif /* !ARDUINO_ARCH_ESP8266 */

#endif /* DEVUI_ARDUINO_DEVUI_FILE_H */
