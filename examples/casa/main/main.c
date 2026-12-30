/* A casa do guia "O esquema" (docs/esquema.md), em C: um termômetro, uma lâmpada com intensidade e um portão. O casa.json diz o
 * que a placa tem e o que ela faz; a compilação tira dele o casa.h, que este programa usa, e o web/casa.js, que a página usa.
 * A mesma casa no Arduino: arduino/examples/Casa. O que ligar em cada pino: README.md. */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "exemplo_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "casa.h" /* gerado do casa.json */

#define LAMPADA GPIO_NUM_4 /* um LED com resistor de 220 ohms */
#define PORTAO GPIO_NUM_2  /* ligado enquanto o portão está aberto: num produto, o relé do motor */
#define ENERGIA GPIO_NUM_5 /* ligado ao GND, faz de conta que faltou energia no motor */
#if CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C6
#define BOTAO GPIO_NUM_9 /* o botão BOOT da placa */
#else
#define BOTAO GPIO_NUM_0
#endif

static int64_t aberto_ate; /* em ms; 0: fechado */

static int64_t agora_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool tem_energia(void)
{
    return gpio_get_level(ENERGIA) == 1;
}

static void abrir_por_segundos(uint16_t segundos)
{
    aberto_ate = agora_ms() + segundos * 1000;
}

static bool portao_esta_aberto(void)
{
    return agora_ms() < aberto_ate;
}

/* Uma temperatura de mentira, que sobe e desce 2 graus em 10 minutos. Troque pela leitura do seu sensor; se ela falhar,
 * devolva NAN, e a página mostra que não há valor. */
static float ler_temperatura(void)
{
    return 23.0f + 2.0f * sinf((float)(agora_ms() % 600000) * (6.2831853f / 600000.0f));
}

/* true uma vez a cada aperto */
static bool botao_apertado(void)
{
    static int antes = 1;
    static int64_t mudou;
    const int agora = gpio_get_level(BOTAO);
    if (agora == antes || agora_ms() - mudou < 30) { /* o contato treme por uns instantes */
        return false;
    }
    antes = agora;
    mudou = agora_ms();
    return agora == 0;
}

static void pinos_begin(void)
{
    const ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                       .duty_resolution = LEDC_TIMER_8_BIT, /* de 0 a 255, como o campo do esquema */
                                       .timer_num = LEDC_TIMER_0,
                                       .freq_hz = 1000,
                                       .clk_cfg = LEDC_AUTO_CLK};
    const ledc_channel_config_t canal = {.gpio_num = LAMPADA,
                                         .speed_mode = LEDC_LOW_SPEED_MODE,
                                         .channel = LEDC_CHANNEL_0,
                                         .timer_sel = LEDC_TIMER_0};
    const gpio_config_t entradas = {.pin_bit_mask = (1ULL << ENERGIA) | (1ULL << BOTAO),
                                    .mode = GPIO_MODE_INPUT,
                                    .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ESP_ERROR_CHECK(ledc_channel_config(&canal));
    ESP_ERROR_CHECK(gpio_config(&entradas));
    ESP_ERROR_CHECK(gpio_reset_pin(PORTAO));
    ESP_ERROR_CHECK(gpio_set_direction(PORTAO, GPIO_MODE_OUTPUT));
}

static void ajustar_lampada(uint8_t intensidade)
{
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, intensidade));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
}

/* A action do portão: a página chamou. */
static uint16_t abrir(const CasaPortaoAbrirParams *p, const devui_thing_who_t *quem)
{
    (void)quem; /* quem pediu: aqui não importa */
    if (!tem_energia()) {
        return CASA_PORTAO_ABRIR_SEM_ENERGIA;
    }
    abrir_por_segundos(p->tempo);
    return 0; /* ok */
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    exemplo_wifi_start(); /* a rede do menuconfig */
    pinos_begin();

    casa.on.portao_abrir = abrir;
    casa.temperatura = ler_temperatura();
    /* a chave do produto, do menuconfig; vazia, a placa funciona sem produto, e não há histórico nem API */
    ESP_ERROR_CHECK(casa_begin(&casa, CONFIG_EXAMPLE_PROJECT_KEY[0] != '\0' ? CONFIG_EXAMPLE_PROJECT_KEY : NULL));

    for (;;) {
        ajustar_lampada(casa.lampada.intensidade); /* a página pode ter mudado */
        casa.temperatura = ler_temperatura();
        casa.portao.aberto = portao_esta_aberto();
        ESP_ERROR_CHECK(gpio_set_level(PORTAO, casa.portao.aberto));
        if (botao_apertado()) {
            abrir_por_segundos(5);
            casa_ui_portao_abrir(&casa, &(CasaPortaoAbrirParams){.tempo = 5}); /* avisa as telas abertas */
        }
        casa_loop(&casa, 20); /* atende os pedidos e dorme até 20 ms */
    }
}
