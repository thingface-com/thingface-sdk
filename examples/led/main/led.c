/* The board's LED, by chip (menuconfig, "devui LED example"): a plain LED on a GPIO (the ESP32 boards that have one),
 * the addressable RGB LED of the S3, C3 and C6 DevKits (WS2812, through espressif/led_strip over the RMT), or none (the
 * P4 of the test setup, whose board has no user LED known yet: the state shows only in the log). */

#include <stdbool.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_EXAMPLE_LED_RGB
#include "led_strip.h"

static led_strip_handle_t strip;
#elif CONFIG_EXAMPLE_LED_PLAIN
#include "driver/gpio.h"
#endif

static const char *TAG = "led";

void led_set(bool on)
{
#if CONFIG_EXAMPLE_LED_RGB
    if (strip == NULL) {
        return;
    }
    if (on) {
        led_strip_set_pixel(strip, 0, CONFIG_EXAMPLE_LED_RGB_LEVEL, CONFIG_EXAMPLE_LED_RGB_LEVEL,
                            CONFIG_EXAMPLE_LED_RGB_LEVEL);
        led_strip_refresh(strip);
    } else {
        led_strip_clear(strip);
    }
#elif CONFIG_EXAMPLE_LED_PLAIN
    gpio_set_level(CONFIG_EXAMPLE_LED_GPIO, on);
#else
    (void)on;
#endif
}

/* Sets the LED up, logs its kind and pin, and blinks it 3 times, so the board can be checked by eye at boot. */
void led_init(void)
{
#if CONFIG_EXAMPLE_LED_RGB
    const led_strip_config_t sc = {
        .strip_gpio_num = CONFIG_EXAMPLE_LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rc = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    esp_err_t r = led_strip_new_rmt_device(&sc, &rc, &strip);
    ESP_LOGI(TAG, "LED: RGB endereçável (WS2812, led_strip pelo RMT) no GPIO %d: %s", CONFIG_EXAMPLE_LED_GPIO,
             esp_err_to_name(r));
    if (r != ESP_OK) {
        strip = NULL;
        return;
    }
#elif CONFIG_EXAMPLE_LED_PLAIN
    gpio_reset_pin(CONFIG_EXAMPLE_LED_GPIO);
    gpio_set_direction(CONFIG_EXAMPLE_LED_GPIO, GPIO_MODE_OUTPUT);
    ESP_LOGI(TAG, "LED: simples no GPIO %d (nível alto acende)", CONFIG_EXAMPLE_LED_GPIO);
#else
    ESP_LOGI(TAG, "LED: nenhum (o estado só no log)");
    return;
#endif
    for (int i = 0; i < 3; i++) {
        led_set(true);
        vTaskDelay(pdMS_TO_TICKS(250));
        led_set(false);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    ESP_LOGI(TAG, "LED: piscou 3 vezes");
}
