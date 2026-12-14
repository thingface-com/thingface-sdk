/* The LED's brightness, 0..100, by chip (Kconfig "The board's LED"): the PWM of the LEDC on a plain LED, the level of
 * the addressable RGB LED (white), or none. The value is absolute (D8): the same message twice leaves the same LED.
 * The last value is kept in the NVS, so the board comes back with it. */

#include "esp_log.h"
#include "estado.h"
#include "nvs.h"

#if CONFIG_EXAMPLE_LED_RGB
#include "led_strip.h"
static led_strip_handle_t strip;
#elif CONFIG_EXAMPLE_LED_PLAIN
#include "driver/ledc.h"
#define LEDC_MODE LEDC_LOW_SPEED_MODE
#define LEDC_CH LEDC_CHANNEL_0
#define LEDC_BITS LEDC_TIMER_10_BIT
#define LEDC_FULL ((1u << 10) - 1u)
#endif

static const char *TAG = "brilho";
static int level; /* the last value set */

static void keep(int percent)
{
    nvs_handle_t h;
    if (nvs_open("estado", NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u8(h, "brilho", (uint8_t)percent);
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

bool brightness_set(int percent)
{
    esp_err_t r = ESP_OK;
    if (percent < 0 || percent > BRIGHTNESS_MAX) {
        return false;
    }
#if CONFIG_EXAMPLE_LED_RGB
    if (strip == NULL) {
        return false;
    }
    uint32_t v = (uint32_t)percent * 255u / BRIGHTNESS_MAX;
    r = percent == 0 ? led_strip_clear(strip) : led_strip_set_pixel(strip, 0, v, v, v);
    if (r == ESP_OK && percent != 0) {
        r = led_strip_refresh(strip);
    }
#elif CONFIG_EXAMPLE_LED_PLAIN
    r = ledc_set_duty(LEDC_MODE, LEDC_CH, (uint32_t)percent * LEDC_FULL / BRIGHTNESS_MAX);
    if (r == ESP_OK) {
        r = ledc_update_duty(LEDC_MODE, LEDC_CH);
    }
#endif
    if (r != ESP_OK) {
        ESP_LOGW(TAG, "brilho %d%%: %s", percent, esp_err_to_name(r));
        return false;
    }
    level = percent;
    keep(percent);
    return true;
}

int brightness_get(void)
{
#if CONFIG_EXAMPLE_LED_PLAIN
    /* what the LEDC holds now, back in percent (rounded): the page's "done" shows the hardware, not the request */
    return (int)((ledc_get_duty(LEDC_MODE, LEDC_CH) * BRIGHTNESS_MAX + LEDC_FULL / 2u) / LEDC_FULL);
#else
    return level;
#endif
}

void brightness_init(void)
{
    uint8_t kept = 0;
    nvs_handle_t h;
    if (nvs_open("estado", NVS_READONLY, &h) == ESP_OK) {
        (void)nvs_get_u8(h, "brilho", &kept);
        nvs_close(h);
    }
#if CONFIG_EXAMPLE_LED_RGB
    const led_strip_config_t sc = {
        .strip_gpio_num = CONFIG_EXAMPLE_LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rc = {.clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 10 * 1000 * 1000};
    esp_err_t r = led_strip_new_rmt_device(&sc, &rc, &strip);
    ESP_LOGI(TAG, "LED: RGB endereçável no GPIO %d: %s", CONFIG_EXAMPLE_LED_GPIO, esp_err_to_name(r));
    if (r != ESP_OK) {
        strip = NULL;
    }
#elif CONFIG_EXAMPLE_LED_PLAIN
    const ledc_timer_config_t tc = {.speed_mode = LEDC_MODE,
                                    .duty_resolution = LEDC_BITS,
                                    .timer_num = LEDC_TIMER_0,
                                    .freq_hz = 5000,
                                    .clk_cfg = LEDC_AUTO_CLK};
    const ledc_channel_config_t cc = {.gpio_num = CONFIG_EXAMPLE_LED_GPIO,
                                      .speed_mode = LEDC_MODE,
                                      .channel = LEDC_CH,
                                      .timer_sel = LEDC_TIMER_0,
                                      .duty = 0};
    esp_err_t r = ledc_timer_config(&tc);
    if (r == ESP_OK) {
        r = ledc_channel_config(&cc);
    }
    ESP_LOGI(TAG, "LED: simples no GPIO %d, PWM do LEDC a 5 kHz: %s", CONFIG_EXAMPLE_LED_GPIO, esp_err_to_name(r));
#else
    ESP_LOGI(TAG, "LED: nenhum (o brilho só no log e na página)");
#endif
    level = kept <= BRIGHTNESS_MAX ? kept : 0;
    (void)brightness_set(level);
    ESP_LOGI(TAG, "brilho de volta da NVS: %d%%", level);
}
