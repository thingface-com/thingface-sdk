#pragma once

#include <Arduino.h>

/// O Wi-Fi pelo DevUIWifi do SDK, como num produto com tela: sem rede guardada (ou com ela fora do ar por 2 minutos),
/// a placa abre a rede dela, a tela mostra o QR de Wi-Fi, e o celular escolhe a rede na página da placa. Aqui a rede
/// escolhida também pode vir pela serial (DevUIWifi.join, o mesmo teste da página).
///
/// Cada evento do SDK sai na serial como uma linha "@wifi <TIPO> ..." (e "@ap" com o nome e a senha da rede da
/// placa, que a tela mostra de qualquer jeito), para o roteiro.py.
namespace rede
{
    enum class Passo : uint8_t
    {
        fechada,     // a rede da placa não está no ar
        esperando,   // no ar, sem celular nela
        celular,     // um celular entrou na rede da placa
        testando,    // a placa testa a rede escolhida
        nuvem,       // entrou na rede escolhida (tem IP) e busca a nuvem
        senhaErrada, // a rede escolhida recusou a senha
        semResposta, // a rede escolhida não respondeu
        semInternet, // entrou na rede escolhida, mas a nuvem não respondeu em 90 s
        pronta       // entrou e a nuvem respondeu: a rede da placa fecha em 10 s
    };

    struct Configuracao
    {
        // A rede da placa no ar (o QR de Wi-Fi na tela). Separado do passo: sem memória para a nuvem ao lado dela, o
        // SDK a fecha logo depois do IP (CLOSED) e o passo continua (nuvem, e depois pronta ou semInternet).
        bool aberta = false;
        Passo passo = Passo::fechada;
        String redeDaPlaca;
        String senhaDaPlaca;
        String qr;
        String redeEscolhida;
    };

    /// Liga o rádio e o módulo do SDK, antes do DevUI.begin. Não espera a conexão.
    void iniciar();

    /// No loop: os eventos do SDK e as mudanças da conexão na serial, e o heap enquanto a rede da placa está no ar.
    void manter();

    /// Do callback de eventos do DevUI: a resposta da nuvem e o link de pareamento para a página do celular.
    void aoEventoDaNuvem(const void *evento);

    /// A rede escolhida por fora da página (a serial): DevUIWifi.join.
    void escolher(const String &ssid, const String &senha);

    void abrir();
    void fechar();
    void esquecer();

    Configuracao configuracao();
    bool configurada();
    bool conectada();
    String ssid();
    String ip();
    const char *nomeDe(Passo p);
}
