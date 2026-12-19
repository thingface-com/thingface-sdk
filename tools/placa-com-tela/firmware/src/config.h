#pragma once

#include <Arduino.h>

// A placa: ESP32-2432S028 ("Cheap Yellow Display"). Os pinos da tela vêm do platformio.ini (TFT_eSPI por flag).

// Paisagem, com o USB à direita.
#define ROTACAO_TELA 1

// O LED RGB da placa, ativo em nível baixo: apagado aqui (o firmware não o usa).
#define PINO_LED_VERMELHO 4
#define PINO_LED_VERDE 16
#define PINO_LED_AZUL 17

// O nome do produto na página do celular e o começo do nome da rede da placa ("Tela-7K3Q").
#define PRODUTO "Placa com tela"
#define PREFIXO_REDE "Tela"

// Com a rede da placa no ar, o heap vai à serial a cada tanto (o custo da rede, da página e do TLS ao lado do LVGL).
#define HEAP_PERIODO_MS 10000

// Uma linha inteira por vez na serial: o log do ESP-IDF (as outras tasks, o SDK) e o deste firmware passam pela mesma
// trava (saida.cpp), senão as linhas se misturam no meio (visto: "devui:@ conexão..." com o @tela partido em dois).
void saidaIniciar();
void saidaLinha(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void saidaTravar();
void saidaSoltar();
#define LOG(fmt, ...) saidaLinha(fmt "\n", ##__VA_ARGS__)

// O texto de uma String que nunca é nulo. Sem memória, a concatenação de String do Arduino falha e o c_str() devolve
// nullptr: passado ao printf ("%s") ou ao lv_label_set_text, derruba a placa (visto: LoadProhibited no strlen, com a RAM
// de 8 bits no fim durante o TLS da nuvem). Todo texto que vai para a tela ou para a serial passa por aqui.
inline const char *texto(const String &s) { return s.c_str() ? s.c_str() : ""; }
