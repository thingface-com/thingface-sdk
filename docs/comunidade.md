# Projetos da comunidade

Um projeto da comunidade é um produto do ThingFace aberto a qualquer pessoa: o firmware dele aparece no catálogo
(`app.thingface.com/comunidade`) e qualquer usuário o grava na própria placa pelo cabo USB, no navegador, e a placa
entra na conta dele já pareada. As placas instaladas são patrocinadas pelo ThingFace enquanto o projeto estiver aberto:
não contam no plano de ninguém.

## O que o firmware precisa

1. **O pacote de gravação** em pelo menos uma release (veja "Gravação pelo cabo" em [ota.md](ota.md)): quem instala
   recebe a placa inteira apagada e gravada do zero.
2. **O Wi-Fi pela serial (Improv)**, para o portal dar a rede à placa logo depois de gravar. Sem ele, o portal mostra o
   texto "Como configurar o Wi-Fi" da ficha do projeto e espera o código de pareamento na serial.
3. **Nenhuma identidade de fábrica** (`CONFIG_DEVUI_FACTORY_ID`) e nenhum Wi-Fi fixo no código.
4. **O perfil release** (`CONFIG_DEVUI_TRUST_RELEASE=y`, o `gw-v1.thingface.com` e as raízes de produção), sem
   endpoint, porta nem `ca_pem` próprios: a placa instalada é uma placa de produção. O perfil dev (as raízes de staging
   do SDK) não fecha a conexão numa placa apagada, e um `ca_pem` num build release faz o `devui_start` recusar
   (`ESP_ERR_NOT_SUPPORTED`); nos dois casos a placa entra no Wi-Fi, não chega à nuvem e não cria o código de
   pareamento. Nos exemplos do SDK, compile de um checkout limpo: um `main/ca.pem` local (fora do git) vai junto no
   build.

### ESP-IDF: o componente `devui_improv`

O componente fica em `ports/esp-idf/devui_improv` (no Registry, `thingface/devui_improv`, da mesma versão do
`thingface/devui`). Depois do `esp_wifi_start` (modo estação):

```c
#include "devui_improv.h"

static void on_event(const devui_event_t *ev, void *arg)
{
    devui_improv_on_event(ev); /* o código de pareamento e o link dele vão ao Improv */
}

void app_main(void)
{
    /* ... esp_netif_init, esp_event_loop_create_default, esp_wifi_init, esp_wifi_start ... */
    devui_improv_start(NULL); /* ou uma função para as outras linhas da serial */
    /* ... devui_start com on_event ... */
}
```

No `main/CMakeLists.txt`, `REQUIRES devui devui_improv`. O nome que a placa diz em "device information" é o
`CONFIG_DEVUI_IMPROV_DEVICE_NAME`. O exemplo `examples/led` usa o componente.

### Arduino: `DevUIImprov`

```cpp
#include <WiFi.h>
#include <DevUI.h>
#include <DevUIImprov.h>
#include "devui_bundle.h"

void onEvent(const devui_event_t *ev, void *) { DevUIImprov.onEvent(ev); }

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  WiFi.begin();                       // a rede dada antes pelo Improv, guardada pelo core
  DevUIImprov.begin(Serial, "Meu relé");
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");
}

void loop() { DevUIImprov.loop(); }
```

O exemplo completo é o `arduino/examples/Instalavel`. Vale também no ESP8266 (com `ESP8266WiFi.h`).

## Publicar

1. Publique a release com o pacote: `devui firmware publish ... --flash-pack <pasta do build>` (ou o pacote depois,
   pela aba Firmware do produto).
2. No console, abra o produto, aba **Comunidade**: a visibilidade (privado, por link, público), a release de
   instalação, a ficha (descrição curta, placa-alvo, como configurar o Wi-Fi, link externo), o nome público da conta e
   a cláusula da comunidade dos termos de desenvolvedor.
3. A aba diz o que ainda falta: plano pago, e-mail verificado, segundo fator, a release com pacote, o "só pelo QR"
   desligado, a proteção mínima da chave em 0, o nome público e a cláusula.

"Por link" serve para testar: o projeto não aparece no catálogo, e instala quem tem o link que a aba mostra.

## O que acontece com as placas instaladas

- A placa é de quem instalou: ele a usa, convida, transfere e remove como qualquer outra.
- Ela recebe as atualizações que você implantar no produto; o dono sempre pode adiar cada uma.
- Você vê a frota (o identificador, online, a versão, a saúde), nunca quem é o dono nem os dados.
- Voltar o projeto a privado fecha as instalações novas; as placas instaladas seguem funcionando, mas passam a contar
  no plano de cada dono, que recebe um e-mail.
- Cada placa patrocinada tem 300 MB por mês de tráfego; passado isso, ela desacelera (4 KB/s) até o mês virar.
