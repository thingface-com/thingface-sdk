#pragma once

#include <Arduino.h>

/// A tela da placa (320x240, paisagem), em LVGL, no arranjo de um produto: no alto, o nome (ou um aviso) e o ponto
/// da conexão; no meio, o cartão com QR (o Wi-Fi pelo celular, ou o cadastro) ou o cartão "pronta"; embaixo, a faixa
/// dos passos da configuração ("1. Wi-Fi > 2. Sua conta").
///
/// O LVGL desenha num buffer parcial de 40 linhas (25 KB, em .bss) e o TFT_eSPI empurra os pixels; o pool do LVGL é
/// de 16 KB. É a memória de um produto de verdade, que disputa o heap com a rede da placa e o TLS da nuvem.
namespace tela
{
    constexpr int16_t LARGURA = 320;
    constexpr int16_t ALTURA = 240;

    /// O cartão com QR. Sem título, ele não aparece.
    struct Cartao
    {
        String titulo;   // "CONECTE AO WI-FI"
        String texto;    // o convite, até três linhas
        String linhaA;   // o nome da rede da placa (até duas linhas)
        String linhaB;
        String destaque; // a senha da rede da placa, ou o código de pareamento
        String qr;       // o texto do QR
        bool qrDireita = false; // o cartão do cadastro, espelhado em relação ao do Wi-Fi

        bool operator!=(const Cartao &o) const
        {
            return titulo != o.titulo || texto != o.texto || linhaA != o.linhaA || linhaB != o.linhaB ||
                   destaque != o.destaque || qr != o.qr || qrDireita != o.qrDireita;
        }
    };

    struct Quadro
    {
        bool online = false; // o ponto do alto: verde com a nuvem
        String aviso;        // sobre a rede e a nuvem: toma o lugar do nome, no alto
        Cartao cartao;
        // Sem cartão com QR: o cartão "pronta", com estas linhas.
        String pronta1, pronta2;
        // A configuração por fazer: 0, nenhuma; 1, o Wi-Fi; 2, a conta.
        uint8_t passoConfig = 0;
    };

    void iniciar();

    /// Atualiza só o que mudou desde o último quadro.
    void desenhar(const Quadro &q);

    /// No loop: o LVGL redesenha o que ficou sujo.
    void atender();

    /// Uma linha da tela em RGB565, para a captura pela serial (comando TELA).
    void lerLinha(int16_t y, uint16_t *destino);
}
