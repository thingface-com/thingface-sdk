#pragma once

#include <Arduino.h>

/// A nuvem ThingFace, só o que a configuração de um produto com tela usa: online ou não, o código e o link de
/// pareamento, e se a placa tem dono (guardado na NVS, como um produto faz: o SDK não diz isso ao app). Cada mudança
/// sai na serial como "@nuvem ...", "@par ..." ou "@dono ...".
namespace nuvem
{
    void iniciar();
    void atender();

    bool online();
    /// Sabidamente sem dono (o código chegou, desparearam, reset de fábrica, ou a placa subiu sem Wi-Fi guardado).
    bool semDono();
    void marcarSemDono();
    const char *codigoDePareamento(); // "XXXX-XXXX", vazio com dono ou antes do código
    const char *linkDePareamento();
    const char *deviceId();
    bool resetDeFabrica();
}
