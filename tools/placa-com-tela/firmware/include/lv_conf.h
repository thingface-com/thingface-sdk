/**
 * Configuração do LVGL da placa com tela: a de um produto LVGL numa CYD, com as fontes da biblioteca.
 *
 * Mora aqui, em include/, e não dentro da pasta da biblioteca: o PlatformIO
 * sobrescreve a pasta da lib a cada instalação. Quem faz o LVGL achar este
 * arquivo é `-DLV_CONF_INCLUDE_SIMPLE` no platformio.ini. Só está escrito o que
 * difere do padrão: lv_conf_internal.h dá valor a todo o resto.
 */
// Guard clássico, e não #pragma once: o LVGL confere se a macro LV_CONF_H ficou
// definida para saber se este arquivo chegou a ser lido.
#ifndef LV_CONF_H
#define LV_CONF_H

// RGB565, como o painel.
#define LV_COLOR_DEPTH 16

// Pool próprio, estático, em vez de malloc: o consumo aparece no `size` e não
// disputa heap com a sessão TLS da nuvem. A tela daqui é uma só, com uma dúzia
// de objetos; 16 KB sobram (uma tela de produto mais pesada usa uns 9 KB). O QR
// do cadastro pega uns 2,5 KB dele enquanto a placa não tem dono.
#define LV_USE_STDLIB_MALLOC LV_STDLIB_BUILTIN
#define LV_MEM_SIZE (16 * 1024)

// As Montserrat que vêm com a biblioteca (só ASCII: os textos da tela daqui não têm acento). O produto de verdade
// gera fontes próprias com os acentos; o tamanho delas não muda o que se testa aqui (a memória é a do pool e do
// buffer, e as fontes ficam na flash).
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_DEFAULT &lv_font_montserrat_12

// Um retângulo no lugar do glifo que faltar: na tela de teste, ele se vê; um buraco, não.
#define LV_USE_FONT_PLACEHOLDER 1

// A tela tem rótulos, botões e retângulos, e o QR do cadastro (que é um canvas,
// e o canvas é uma imagem).
#define LV_USE_LABEL 1
#define LV_USE_BUTTON 1

#define LV_USE_IMAGE 1
#define LV_USE_CANVAS 1
#define LV_USE_FLEX 1 // o ícone e o texto dos botões, lado a lado e centrados
#define LV_USE_GRID 0
#define LV_USE_3DTEXTURE 0
#define LV_USE_ANIMIMG 0
#define LV_USE_ARC 0
#define LV_USE_ARCLABEL 0
#define LV_USE_BAR 0
#define LV_USE_BUTTONMATRIX 0
#define LV_USE_CALENDAR 0
#define LV_USE_CHART 0
#define LV_USE_CHECKBOX 0
#define LV_USE_DROPDOWN 0
#define LV_USE_GIF 0
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_IME_PINYIN 0
#define LV_USE_KEYBOARD 0
#define LV_USE_LED 0
#define LV_USE_LINE 0
#define LV_USE_LIST 0
#define LV_USE_LOTTIE 0
#define LV_USE_MENU 0
#define LV_USE_MSGBOX 0
#define LV_USE_ROLLER 0
#define LV_USE_SCALE 0
#define LV_USE_SLIDER 0
#define LV_USE_SPAN 0
#define LV_USE_SPINBOX 0
#define LV_USE_SPINNER 0
#define LV_USE_SWITCH 0
#define LV_USE_TABLE 0
#define LV_USE_TABVIEW 0
#define LV_USE_TEXTAREA 0
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0
#define LV_USE_QRCODE 1 // o cartão de cadastro: 1 bit por pixel, 2,5 KB do pool

#define LV_USE_OBSERVER 0
#define LV_USE_LZ4 0
#define LV_USE_THORVG 0
#define LV_USE_EGL 0
#define LV_USE_OBJ_ID_BUILTIN 0
#define LV_USE_OBJ_PROPERTY_NAME 0

// Sem tema: cada objeto recebe o estilo que a tela mandar, e nada mais.
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_SIMPLE 0
#define LV_USE_THEME_MONO 0

// O log do LVGL desligado: a serial é o canal por onde a captura de tela passa.
#define LV_USE_LOG 0

#endif /* LV_CONF_H */
