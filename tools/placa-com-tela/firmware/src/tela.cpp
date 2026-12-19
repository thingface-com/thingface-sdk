#include "tela.h"

#include <TFT_eSPI.h>
#include <lvgl.h>

#include "config.h"

#ifndef LV_CONF_H
#error "lv_conf.h de include/ nao foi lido: confira -DLV_CONF_INCLUDE_SIMPLE e -I include"
#endif
#if LV_COLOR_DEPTH != 16
#error "LV_COLOR_DEPTH precisa ser 16: o painel e RGB565"
#endif

namespace tela
{
    namespace
    {
        TFT_eSPI tft;

        constexpr int32_t LINHAS_DO_BUFFER = 40;
        alignas(4) uint8_t buffer[LARGURA * LINHAS_DO_BUFFER * 2];
        lv_display_t *display = nullptr;

        // Cores puxadas para o painel TN da CYD, de pouco contraste.
        const lv_color_t FUNDO = lv_color_hex(0x000000);
        const lv_color_t CARTAO = lv_color_hex(0x0E141C);
        const lv_color_t APAGADO = lv_color_hex(0xD3DCE6);
        const lv_color_t FRACO = lv_color_hex(0xA9B6C4);
        const lv_color_t VERDE = lv_color_hex(0x3EE6A6);
        const lv_color_t AMBAR = lv_color_hex(0xFFC247);
        const lv_color_t AZUL = lv_color_hex(0xA6D2FF);

        constexpr int16_t MARGEM = 8;
        constexpr int16_t TOPO_Y = 8;
        constexpr int16_t TOPO_H = 16;
        constexpr int16_t MEIO_Y = TOPO_Y + TOPO_H + MARGEM;  // 32
        constexpr int16_t BAIXO_H = 52;
        constexpr int16_t BAIXO_Y = ALTURA - MARGEM - BAIXO_H; // 180
        constexpr int16_t MEIO_H = BAIXO_Y - MARGEM - MEIO_Y;  // 140
        constexpr int16_t RAIO = 12;
        constexpr int16_t PONTO = 6;
        // O QR: 140 px, a altura do meio (o mesmo cálculo de um produto: 4 px por módulo nas versões 3 e 4).
        constexpr int16_t QR_LADO = MEIO_H;
        constexpr int16_t CARTAO_L = LARGURA - 2 * MARGEM;
        constexpr int16_t TEXTO_X = QR_LADO + 12;
        constexpr int16_t TEXTO_L = CARTAO_L - TEXTO_X - 10;

        lv_obj_t *rTitulo = nullptr;
        lv_obj_t *pOnline = nullptr;
        lv_obj_t *cPronta = nullptr;
        lv_obj_t *rPronta1 = nullptr;
        lv_obj_t *rPronta2 = nullptr;
        lv_obj_t *cQr = nullptr;
        lv_obj_t *qrObj = nullptr;
        lv_obj_t *rQrTitulo = nullptr;
        lv_obj_t *rQrTexto = nullptr;
        lv_obj_t *rQrLinhaA = nullptr;
        lv_obj_t *rQrLinhaB = nullptr;
        lv_obj_t *rQrDestaque = nullptr;
        lv_obj_t *cPassos = nullptr;
        lv_obj_t *rPasso1 = nullptr;
        lv_obj_t *rPasso2 = nullptr;

        bool primeiro = true;
        Quadro visto;

        void aoDescarregar(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
        {
            const int32_t largura = area->x2 - area->x1 + 1;
            const int32_t altura = area->y2 - area->y1 + 1;
            tft.startWrite();
            tft.setAddrWindow(area->x1, area->y1, largura, altura);
            tft.pushPixels(pixels, largura * altura);
            tft.endWrite();
            lv_display_flush_ready(disp);
        }

        uint32_t relogioDoLvgl() { return millis(); }

        lv_obj_t *painel(lv_obj_t *pai, int16_t x, int16_t y, int16_t largura, int16_t altura, lv_color_t cor, int16_t raio)
        {
            lv_obj_t *p = lv_obj_create(pai);
            lv_obj_remove_style_all(p);
            lv_obj_set_pos(p, x, y);
            lv_obj_set_size(p, largura, altura);
            lv_obj_set_style_bg_color(p, cor, 0);
            lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(p, raio, 0);
            lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
            return p;
        }

        lv_obj_t *rotulo(lv_obj_t *pai, const lv_font_t *fonte, lv_color_t cor, int16_t x, int16_t centroY, int16_t largura,
                         lv_text_align_t alinhamento)
        {
            lv_obj_t *r = lv_label_create(pai);
            lv_obj_set_style_text_font(r, fonte, 0);
            lv_obj_set_style_text_color(r, cor, 0);
            lv_obj_set_style_text_align(r, alinhamento, 0);
            lv_label_set_long_mode(r, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_width(r, largura);
            const int32_t altura = lv_font_get_line_height(fonte);
            lv_obj_set_height(r, altura);
            lv_obj_set_pos(r, x, centroY - altura / 2);
            lv_label_set_text(r, "");
            return r;
        }

        lv_obj_t *paragrafo(lv_obj_t *pai, const lv_font_t *fonte, lv_color_t cor, int16_t x, int16_t y, int16_t largura)
        {
            lv_obj_t *r = lv_label_create(pai);
            lv_obj_set_style_text_font(r, fonte, 0);
            lv_obj_set_style_text_color(r, cor, 0);
            lv_obj_set_style_text_line_space(r, 2, 0);
            lv_label_set_long_mode(r, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_width(r, largura);
            lv_obj_set_pos(r, x, y);
            lv_label_set_text(r, "");
            return r;
        }

        void montar()
        {
            lv_obj_t *fundo = lv_screen_active();
            lv_obj_remove_style_all(fundo);
            lv_obj_set_style_bg_color(fundo, FUNDO, 0);
            lv_obj_set_style_bg_opa(fundo, LV_OPA_COVER, 0);
            lv_obj_remove_flag(fundo, LV_OBJ_FLAG_SCROLLABLE);

            const int16_t topoMeio = TOPO_Y + TOPO_H / 2;
            rTitulo = rotulo(fundo, &lv_font_montserrat_14, APAGADO, MARGEM + 4, topoMeio, LARGURA - 2 * MARGEM - 24,
                             LV_TEXT_ALIGN_LEFT);
            pOnline = painel(fundo, LARGURA - MARGEM - 4 - PONTO, topoMeio - PONTO / 2, PONTO, PONTO, FRACO, PONTO / 2);

            cPronta = painel(fundo, MARGEM, MEIO_Y, CARTAO_L, MEIO_H, CARTAO, RAIO);
            rPronta1 = rotulo(cPronta, &lv_font_montserrat_20, VERDE, 12, 40, CARTAO_L - 24, LV_TEXT_ALIGN_CENTER);
            rPronta2 = paragrafo(cPronta, &lv_font_montserrat_12, APAGADO, 12, 70, CARTAO_L - 24);
            lv_obj_set_style_text_align(rPronta2, LV_TEXT_ALIGN_CENTER, 0);

            cQr = painel(fundo, MARGEM, MEIO_Y, CARTAO_L, MEIO_H, CARTAO, RAIO);
            rQrTitulo = rotulo(cQr, &lv_font_montserrat_14, AMBAR, TEXTO_X, 14, TEXTO_L, LV_TEXT_ALIGN_LEFT);
            rQrTexto = paragrafo(cQr, &lv_font_montserrat_12, APAGADO, TEXTO_X, 26, TEXTO_L);
            rQrLinhaA = paragrafo(cQr, &lv_font_montserrat_12, APAGADO, TEXTO_X, 62, TEXTO_L);
            lv_obj_set_height(rQrLinhaA, 2 * lv_font_get_line_height(&lv_font_montserrat_12) + 2);
            rQrLinhaB = rotulo(cQr, &lv_font_montserrat_12, FRACO, TEXTO_X, 102, TEXTO_L, LV_TEXT_ALIGN_LEFT);
            rQrDestaque = rotulo(cQr, &lv_font_montserrat_16, AZUL, TEXTO_X, 124, TEXTO_L, LV_TEXT_ALIGN_LEFT);
            lv_obj_add_flag(cQr, LV_OBJ_FLAG_HIDDEN);

            cPassos = painel(fundo, MARGEM, BAIXO_Y, CARTAO_L, BAIXO_H, CARTAO, RAIO);
            const int16_t lado = (CARTAO_L - 24) / 2;
            rPasso1 = rotulo(cPassos, &lv_font_montserrat_16, FRACO, 0, BAIXO_H / 2, lado, LV_TEXT_ALIGN_CENTER);
            lv_label_set_text(rotulo(cPassos, &lv_font_montserrat_16, FRACO, lado, BAIXO_H / 2, 24, LV_TEXT_ALIGN_CENTER),
                              ">");
            rPasso2 = rotulo(cPassos, &lv_font_montserrat_16, FRACO, lado + 24, BAIXO_H / 2, lado, LV_TEXT_ALIGN_CENTER);
        }

        void cartaoQr(const Cartao &c)
        {
            const bool mostrar = c.titulo.length() > 0;
            if (mostrar && c.qr.length())
            {
                if (!qrObj)
                {
                    qrObj = lv_qrcode_create(cQr);
                    lv_qrcode_set_size(qrObj, QR_LADO);
                    lv_qrcode_set_dark_color(qrObj, lv_color_hex(0x000000));
                    lv_qrcode_set_light_color(qrObj, lv_color_hex(0xFFFFFF));
                    lv_obj_set_pos(qrObj, 0, 0);
                }
                if (lv_qrcode_update(qrObj, texto(c.qr), c.qr.length()) != LV_RESULT_OK)
                    LOG("tela: o QR nao foi montado (%u caracteres)", (unsigned)c.qr.length());
            }
            else if (qrObj)
            {
                lv_obj_delete(qrObj);
                qrObj = nullptr;
            }
            if (mostrar)
            {
                const int16_t textoX = c.qrDireita ? 12 : TEXTO_X;
                if (qrObj) lv_obj_set_x(qrObj, c.qrDireita ? CARTAO_L - QR_LADO : 0);
                for (lv_obj_t *r : {rQrTitulo, rQrTexto, rQrLinhaA, rQrLinhaB, rQrDestaque}) lv_obj_set_x(r, textoX);
                lv_label_set_text(rQrTitulo, texto(c.titulo));
                lv_label_set_text(rQrTexto, texto(c.texto));
                lv_label_set_text(rQrLinhaA, texto(c.linhaA));
                lv_label_set_text(rQrLinhaB, texto(c.linhaB));
                lv_label_set_text(rQrDestaque, texto(c.destaque));
                lv_obj_remove_flag(cQr, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(cPronta, LV_OBJ_FLAG_HIDDEN);
            }
            else
            {
                lv_obj_add_flag(cQr, LV_OBJ_FLAG_HIDDEN);
                lv_obj_remove_flag(cPronta, LV_OBJ_FLAG_HIDDEN);
            }
        }

        void rodape(uint8_t passo)
        {
            if (passo == 0)
            {
                lv_label_set_text(rPasso1, "Wi-Fi ok");
                lv_label_set_text(rPasso2, "Conta ok");
                lv_obj_set_style_text_color(rPasso1, FRACO, 0);
                lv_obj_set_style_text_color(rPasso2, FRACO, 0);
                return;
            }
            lv_label_set_text(rPasso1, passo == 1 ? "1. Wi-Fi" : "Wi-Fi ok");
            lv_label_set_text(rPasso2, "2. Sua conta");
            lv_obj_set_style_text_color(rPasso1, passo == 1 ? VERDE : FRACO, 0);
            lv_obj_set_style_text_color(rPasso2, passo == 2 ? VERDE : FRACO, 0);
        }
    }

    void iniciar()
    {
        tft.init();
        // A curva de gama de um painel de lote novo: outra curva e de volta à 1 (o conserto conhecido da CYD).
        tft.writecommand(0x26);
        tft.writedata(2);
        delay(120);
        tft.writecommand(0x26);
        tft.writedata(1);
        tft.setRotation(ROTACAO_TELA);
        tft.fillScreen(TFT_BLACK);
        tft.setSwapBytes(true); // o LVGL entrega RGB565 com o byte baixo primeiro
        pinMode(TFT_BL, OUTPUT);
        digitalWrite(TFT_BL, TFT_BACKLIGHT_ON);

        lv_init();
        lv_tick_set_cb(relogioDoLvgl);
        display = lv_display_create(LARGURA, ALTURA);
        lv_display_set_flush_cb(display, aoDescarregar);
        lv_display_set_buffers(display, buffer, nullptr, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
        montar();
        primeiro = true;
    }

    void desenhar(const Quadro &q)
    {
        if (primeiro || q.aviso != visto.aviso)
        {
            lv_label_set_text(rTitulo, q.aviso.length() ? texto(q.aviso) : PRODUTO);
            lv_obj_set_style_text_color(rTitulo, q.aviso.length() ? AMBAR : APAGADO, 0);
        }
        if (primeiro || q.cartao != visto.cartao) cartaoQr(q.cartao);
        if (primeiro || q.pronta1 != visto.pronta1) lv_label_set_text(rPronta1, texto(q.pronta1));
        if (primeiro || q.pronta2 != visto.pronta2) lv_label_set_text(rPronta2, texto(q.pronta2));
        if (primeiro || q.online != visto.online) lv_obj_set_style_bg_color(pOnline, q.online ? VERDE : FRACO, 0);
        if (primeiro || q.passoConfig != visto.passoConfig) rodape(q.passoConfig);
        visto = q;
        primeiro = false;
    }

    void atender() { lv_timer_handler(); }

    void lerLinha(int16_t y, uint16_t *destino)
    {
        tft.readRect(0, y, LARGURA, 1, destino);
        // o readRect entrega os dois bytes trocados (a ordem do barramento), sem olhar o setSwapBytes
        for (int16_t x = 0; x < LARGURA; x++) destino[x] = (uint16_t)((destino[x] << 8) | (destino[x] >> 8));
    }
}
