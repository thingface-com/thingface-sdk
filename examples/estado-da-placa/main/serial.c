/* The test control of F1 T3.5 (CONFIG_EXAMPLE_ESTADO_TEST_CMDS, sdkconfig.test): "estado-travar N" on the console's
 * UART stalls the owner task for N seconds (1..3600). The page must then show the last portrait as old, with its old
 * time, never as current, and a brightness asked meanwhile never gets its "done". Without the option, nothing here is
 * compiled; on a console over the USB-Serial/JTAG the command is not read (examples/led's improv.c says what that
 * driver needs on the C3). */

#include "estado.h"

#if CONFIG_EXAMPLE_ESTADO_TEST_CMDS && CONFIG_ESP_CONSOLE_UART
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "teste";

static void command(char *line)
{
    static const char cmd[] = "estado-travar ";
    if (strncmp(line, cmd, sizeof cmd - 1u) == 0) {
        long s = strtol(line + sizeof cmd - 1u, NULL, 10);
        if (s >= 1 && s <= 3600) {
            ESP_LOGW(TAG, "estado-travar %ld: a task dona para na próxima volta", s);
            owner_stall((uint32_t)s);
        } else {
            ESP_LOGW(TAG, "estado-travar: de 1 a 3600 s");
        }
    }
}

static void reader(void *arg)
{
    (void)arg;
    char line[64];
    size_t n = 0;
    uint8_t c;
    for (;;) {
        if (uart_read_bytes(CONFIG_ESP_CONSOLE_UART_NUM, &c, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (c == '\r' || c == '\n') {
            line[n] = '\0';
            if (n > 0) {
                command(line);
            }
            n = 0;
        } else if (n < sizeof line - 1u) {
            line[n++] = (char)c;
        }
    }
}

void serial_start(void)
{
    (void)uart_driver_install(CONFIG_ESP_CONSOLE_UART_NUM, 256, 0, 0, NULL, 0);
    xTaskCreate(reader, "serial", 3072, NULL, 2, NULL);
    ESP_LOGW(TAG, "firmware de teste: \"estado-travar N\" na serial trava a task dona (controle da T3.5)");
}
#elif CONFIG_EXAMPLE_ESTADO_TEST_CMDS
#include "esp_log.h"
void serial_start(void)
{
    ESP_LOGW("teste", "estado-travar só pela UART do console: esta placa usa a USB-Serial/JTAG");
}
#else
void serial_start(void)
{
}
#endif
