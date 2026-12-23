# Wi-Fi pelo celular

O cliente compra a placa, liga na tomada e faz tudo pelo celular: põe a placa no Wi-Fi dele, cria a conta e pareia.
Sem cabo, sem computador e sem instalar app. É o módulo opcional `devui_wifi` (no Arduino, `DevUIWifi`), para ESP-IDF e
Arduino na família ESP32.

## Como funciona para o cliente

1. **Placa sem rede guardada.** Ela abre uma rede própria, com WPA2 e senha (por exemplo `Horas-7K3Q`). A tela do
   produto mostra o QR de Wi-Fi dessa rede: a câmera do celular entra nela com um toque. Num produto sem
   tela, o nome e a senha vão na etiqueta ([A rede da placa](#a-rede-da-placa)).
2. **A página abre sozinha.** Ao entrar na rede, o celular abre a página da placa, como numa rede de hotel. Ela lista
   as redes que a placa enxerga, da mais forte para a mais fraca, e avisa que a placa só usa 2,4 GHz. Tem "Atualizar"
   e "Outra rede…", para uma rede oculta.
3. **A senha.** O cliente toca na rede e digita a senha; numa rede aberta, a placa vai direto.
4. **O teste na hora.** A placa testa a rede com a rede dela ainda no ar, e a página mostra o andamento. Senha errada
   aparece embaixo do campo; uma rede que não responde em 30 s oferece "Tentar de novo" ou "Escolher outra rede"; uma
   rede em que a placa não consegue se conectar ao ThingFace em 90 s diz isso, e a placa fica nela, tentando; quando
   conseguir, a página passa a "Pronto".
5. **Pronto.** A página diz "A placa está na rede" e oferece o link de pareamento para copiar. A rede da placa fecha
   10 s depois, e o celular volta sozinho para a rede de antes.
6. **Parear.** O QR de pareamento na tela do produto (ou o link) abre `app.thingface.com/parear?c=…`. Quem ainda não
   tem conta cria uma ali mesmo: o link de confirmação do e-mail volta ao pareamento.
7. **Trocou de roteador.** Se a rede guardada não responde por 2 minutos, a placa abre a rede dela de novo e continua
   tentando a antiga a cada 60 s, sem atrapalhar quem está com o celular na rede da placa. Se a antiga voltar, a rede
   da placa fecha.

A USB continua valendo: o Improv Serial (`devui_improv`, `DevUIImprov`) passa a rede pelo cabo como antes. A rede que
chega pelo cabo (ou que o app passa à estação por conta própria) vira a rede guardada assim que a placa pega IP, e a
rede da placa, se estiver aberta, fecha.

## Ligar

O módulo cuida da conexão da placa com o Wi-Fi do cliente: o app **não** chama `esp_wifi_connect` (no Arduino,
`WiFi.begin`). Chame-o antes de `devui_start`, porque a chave da placa nasce com o rádio ligado.

### ESP-IDF

No `main/CMakeLists.txt`, ponha `devui_wifi` (e `devui_qr`, se for desenhar o QR com o SDK) no `PRIV_REQUIRES`.

```c
#include "devui_wifi.h"

static void on_setup(const devui_wifi_setup_event_t *ev, void *ctx)
{
    if (ev->kind == DEVUI_WIFI_SETUP_OPEN) {
        mostrar_qr(ev->qr_text);   /* WIFI:T:WPA;S:<rede>;P:<senha>;; */
    }
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    devui_wifi_setup_on_event(ev);   /* a resposta da nuvem e o link de pareamento vão para a página */
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));

    devui_wifi_setup_config_t w = DEVUI_WIFI_SETUP_DEFAULT("Contador de horas", "Horas", on_setup, NULL);
    ESP_ERROR_CHECK(devui_wifi_setup_start(&w));

    devui_on_event(on_event, NULL);
    /* ... devui_start(&cfg) */
}
```

O exemplo completo é o [`examples/wifi-celular`](../examples/wifi-celular/README.md).

### Arduino

```cpp
#include <DevUI.h>
#include <DevUIWifi.h>

void onSetup(const devui_wifi_setup_event_t *ev, void *) {
  if (ev->kind == DEVUI_WIFI_SETUP_OPEN) mostrarQr(ev->qr_text);
}
void onEvent(const devui_event_t *ev, void *) { DevUIWifi.onEvent(ev); }

void setup() {
  DevUIWifi.begin("Contador de horas", "Horas", onSetup);   // no lugar de WiFi.begin()
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");
}
```

O exemplo completo é o [`arduino/examples/WifiCelular`](../arduino/examples/WifiCelular/WifiCelular.ino).

## A API

| Função | O que faz |
|---|---|
| `devui_wifi_setup_start(&cfg)` | Liga o módulo: lê a rede guardada, liga o Wi-Fi e entra nela, ou abre a rede da placa quando não há rede. |
| `devui_wifi_setup_on_event(ev)` | Do callback do `devui`: a resposta da nuvem vira o "Pronto" da página, e o link de pareamento vai para ela. |
| `devui_wifi_setup_open()` | Abre a rede da placa agora (um botão do produto), também com a placa online. Fica aberta até a rede da página funcionar ou `devui_wifi_setup_close()`. |
| `devui_wifi_setup_close()` | Fecha a rede da placa. |
| `devui_wifi_setup_forget()` | Esquece a rede guardada (e a senha fixa) e abre a rede da placa. |
| `devui_wifi_setup_is_open()` | Se a rede da placa está no ar. |
| `devui_wifi_setup_join(ssid, pass)` | A rede escolhida por outro caminho que não a página (um console serial, um app, um teste), com a rede da placa no ar: o mesmo teste que a página dispara, e a página o mostra como se um celular tivesse mandado. |
| `devui_wifi_setup_credentials(ssid, pass)` | Com a senha fixa: o nome e a senha da rede da placa, para a etiqueta de fábrica. |
| `devui_wifi_qr_text(out, n, ssid, pass)` | O texto de um QR de Wi-Fi, com os escapes do formato. |

No Arduino, os mesmos nomes no objeto `DevUIWifi`: `begin`, `onEvent`, `open`, `close`, `forget`, `isOpen`, `join` e
`credentials`.

Os eventos (`devui_wifi_setup_event_t.kind`), para a tela do produto:

| Evento | Quando | O que vem |
|---|---|---|
| `DEVUI_WIFI_SETUP_OPEN` | a rede da placa subiu | `ap_ssid`, `ap_pass` e `qr_text` |
| `DEVUI_WIFI_SETUP_PHONE` | um celular entrou ou saiu da rede da placa | `phones` |
| `DEVUI_WIFI_SETUP_TRYING` | a placa testa a rede escolhida | `ssid` |
| `DEVUI_WIFI_SETUP_WRONG_PASSWORD` | a rede recusou a senha duas vezes seguidas, ou uma vez e o prazo de 30 s acabou (uma recusa só também vem do rádio dividido entre a rede da placa e a escolhida) | `ssid` |
| `DEVUI_WIFI_SETUP_NO_ANSWER` | a rede não respondeu em 30 s | `ssid` |
| `DEVUI_WIFI_SETUP_CONNECTED` | a rede escolhida deu IP: daqui em diante ela é a rede guardada, e a placa busca a nuvem (a página mostra "Conectando ao ThingFace") | `ssid` |
| `DEVUI_WIFI_SETUP_NO_INTERNET` | entrou, mas a nuvem não respondeu em 90 s (a rede fica guardada; o `JOINED` vem quando responder) | `ssid` |
| `DEVUI_WIFI_SETUP_JOINED` | entrou e a nuvem respondeu; a rede da placa fecha em 10 s (ou já fechou: ver "Pouca memória") | `ssid` |
| `DEVUI_WIFI_SETUP_CLOSED` | a rede da placa fechou | — |

A tela do produto acompanha os três passos da rede escolhida: "Testando <rede>..." no `TRYING`, "Wi-Fi ok: conectando
ao ThingFace..." no `CONNECTED` e o passo seguinte (o pareamento) no `JOINED`, sem esperar a rede da placa fechar.
Guarde "a rede da placa está no ar" (entre o `OPEN` e o `CLOSED`) separado do passo da rede escolhida: com pouca
memória, o `CLOSED` vem antes do `JOINED`.

Mantenha um `default` no `switch` sobre os eventos: uma versão nova pode acrescentar um (o `CONNECTED` veio na 1.20.0),
e o ESP-IDF compila com `-Werror=switch`. O callback roda na task do módulo ou na do `esp_timer`: só copie o que precisa
e volte. A senha da rede da placa vem
só no `DEVUI_WIFI_SETUP_OPEN`, e o SDK nunca a põe no log.

## Desvincular e apagar o Wi-Fi

Com o módulo ligado antes do `devui_start` (como nos exemplos), a placa diz à nuvem que sabe esquecer a rede, e o
portal mostra, ao desvincular, a opção **Apagar também o Wi-Fi da placa**, que vem marcada:

- **marcada:** a placa sai da conta, esquece a rede guardada e abre a rede dela, com o QR do Wi-Fi, como saiu da
  fábrica. Quem a pegar configura a rede pelo celular e vincula a placa à conta dele;
- **desmarcada:** a placa sai da conta, continua na rede e mostra o QR para vincular a uma conta, como antes.

O app não escreve nada para isso: o próprio SDK esquece a rede e abre a da placa logo depois do callback do
`DEVUI_EV_UNPAIRED`, que traz `forget_wifi` verdadeiro. Use o campo para apagar ali o que o app guarda dele mesmo.
A placa desligada no desvínculo recebe o pedido quando volta a conectar.

O pedido vem assinado pela nuvem, como o próprio desvínculo, e só vale uma vez, na passagem da placa para "sem dono":
depois disso, a rede nova que a pessoa der fica. A placa sem o módulo, ou com um SDK anterior à 1.21.0, não anuncia,
e o portal nem mostra a opção. O reset de fábrica pela própria placa (`devui_factory_reset`) não mexe na rede,
que fica com o app, nem no `device_id`.

## A rede da placa

- **O nome:** o prefixo do app, um hífen e 4 caracteres. Com `DEVUI_WIFI_PASS_EACH_OPEN`, os 4 são sorteados a cada
  abertura, junto com a senha (`Horas-7K3Q`, depois `Horas-M2XD`): o celular guarda a senha de uma rede pelo nome, e a
  câmera de um Android que já leu o QR de um nome reaproveitava a senha velha no QR novo, mesmo com a rede esquecida
  nas configurações. Com `DEVUI_WIFI_PASS_FIXED`, o fim do MAC em hexadecimal (`Horas-3F2A`), sempre o mesmo, como a
  senha. O prefixo tem até 27 bytes, e o nome, até 32. O nome inteiro vem no evento `DEVUI_WIFI_SETUP_OPEN`
  (`ap_ssid`): a tela mostra esse, sem montá-lo.
- **A senha da rede da placa:** em minúsculas, fácil de digitar no celular, de um alfabeto sem letras que se confundem
  (sem `0`/`o`, `1`/`i`/`l`). Uma senha fixa guardada antes da 1.18.1, em maiúsculas, continua valendo. Com
  `DEVUI_WIFI_PASS_EACH_OPEN` (o padrão), 8 caracteres novos a cada abertura: é o caso do produto com tela. Com
  `DEVUI_WIFI_PASS_FIXED`, 12 caracteres para a vida da placa, sorteados uma vez e guardados na NVS: é o caso do
  produto sem tela, com a senha na etiqueta (`devui_wifi_setup_credentials`, num buffer de `DEVUI_WIFI_PASS_BUF`
  bytes). `devui_wifi_setup_forget` a apaga.
- **Sempre com senha:** a rede da placa nunca abre sem senha: WPA2 e WPA3 juntos, ou só WPA2 onde o driver não aceita
  os dois. A senha é a prova de que quem configura está na frente da placa.
- **Quando abre:** sem rede guardada (o primeiro uso, ou depois de `devui_wifi_setup_forget`); quando a rede guardada
  some por 2 minutos (`open_after_ms` muda o prazo); ou quando o app pede (`devui_wifi_setup_open`).
- **Quando fecha:** 10 s depois do "Pronto"; quando a rede guardada volta (a não ser que o app a tenha aberto); com
  `devui_wifi_setup_close`. Sem rede guardada, ela não fecha sozinha: é o único caminho. Fechada pelo app, ela só abre
  sozinha de novo depois de `open_after_ms` (2 minutos), também sem rede guardada.
- **Na flash, só a rede que funcionou:** enquanto o módulo roda, o driver guarda em RAM; a rede da placa e uma rede em
  teste nunca vão para a flash. Depois de um teste que falhou, a placa volta para a rede guardada. Uma rede passada por
  fora (Improv, o app) vai para a flash quando dá IP.

## O QR

O SDK dá os dois textos e, se o produto quiser, a matriz; o desenho fica com o produto, e o SDK não depende de nenhuma
biblioteca de tela.

- O QR de Wi-Fi da rede da placa: `qr_text` do `DEVUI_WIFI_SETUP_OPEN`.
- O link de pareamento: `pair_url` do `DEVUI_EV_PAIR_CODE`.

Com o `devui_qr` (no Arduino, `DevUIQr.h`), `devui_qr_encode` devolve a matriz de um texto (correção M, a menor versão
que caiba), e `devui_qr_module(qr, x, y)` diz se um módulo é escuro. Duas regras para o celular ler de primeira: cada
módulo com um número inteiro de pixels (nunca uma escala fracionária) e uma margem clara em volta.

```c
uint8_t qr[DEVUI_QR_BUF_LEN(6)], tmp[DEVUI_QR_BUF_LEN(6)];
int lado = devui_qr_encode(texto, qr, tmp, 6);          /* 0: não coube na versão 6 */
int px = 140 / (lado + 2);                              /* inteiro, com um módulo de margem de cada lado */
for (int y = 0; y < lado; y++)
    for (int x = 0; x < lado; x++)
        pintar(x0 + (x + 1) * px, y0 + (y + 1) * px, px, devui_qr_module(qr, x, y) ? PRETO : BRANCO);
```

Com LVGL, o `lv_qrcode` faz o mesmo com os mesmos textos, e o produto não carrega dois codificadores:

```c
lv_obj_t *qr = lv_qrcode_create(lv_screen_active());
lv_qrcode_set_size(qr, 140);   /* 33 módulos (versão 4) + 2 de margem: 4 px por módulo */
lv_qrcode_update(qr, texto, strlen(texto));
```

Num produto sem tela, `devui_qr_print` (no Arduino, `DevUIQr::print(texto, Serial)`) desenha o QR na serial com meios
blocos. A linha `pair code` da serial continua igual: o portal a lê em "Ler pela USB".

O exemplo [`arduino/examples/QrNaTela`](../arduino/examples/QrNaTela/QrNaTela.ino) desenha os dois QR numa tela TFT
com o TFT_eSPI.

## Quanto custa

Quem não usa o módulo não paga nada: o `devui_wifi` e o `devui_qr` só entram no firmware que chama as funções deles.
Medido no ESP32 (ESP-IDF 5.5.5 e core Arduino 3.3.12), com a mesma imagem antes e depois:

| O que o firmware faz | Flash | RAM estática (`.data` + `.bss`) |
|---|---|---|
| Só inclui `DevUIWifi.h` e `DevUIQr.h` (ou põe `devui_wifi` e `devui_qr` no `PRIV_REQUIRES`), sem chamar | 0 B | 0 B |
| Chama o `DevUIQr::print` (o QR na serial) | +8.176 B | 0 B |
| Chama o `DevUIWifi.begin` (o Wi-Fi pelo celular inteiro, com a página de 8,4 KB em gzip) | +49.408 B | 0 B |

As duas primeiras linhas compararam a imagem inteira, seção por seção: no Arduino (sketch de 1.096.608 B) e no ESP-IDF
(o exemplo `ola`, 940.496 B), a imagem com os cabeçalhos é do mesmo tamanho e só difere nos bytes da hora da
compilação e dos hashes.

O heap, medido num ESP32-S3 (ESP-IDF 5.5.5, o exemplo `wifi-celular`), com a placa online, o TLS da nuvem de pé e a
rede da placa aberta pelo comando `abrir`:

| Momento | Heap interno livre |
|---|---|
| Rede da placa fechada | 223.748 B |
| Rede da placa aberta (o ponto de acesso, a página, o DNS e a busca de redes) | 194.408 B: **29,3 KB** a menos |
| O mínimo com ela aberta | 189.316 B: um pico de **~34 KB** |
| Fechada de novo | 223.060 B, o mesmo em cinco aberturas seguidas |

Os 688 B que ficam depois da primeira abertura são a interface de rede do ponto de acesso, que o módulo cria uma vez e
mantém. Os dois exemplos imprimem o heap livre e o mínimo a cada 5 s, para medir a sua placa.

Com a rede da placa fechada, sobram só o estado de controle (algumas centenas de bytes no heap) e um `esp_timer`. A rede da
placa, a página, o DNS e os buffers nascem quando ela abre e são liberados quando ela fecha.

### Pouca memória: a rede da placa fecha antes da nuvem

O momento mais apertado é a entrada na rede escolhida: a placa abre a conexão segura com a nuvem enquanto a rede dela
ainda está de pé. Num ESP32 sem PSRAM, com o core Arduino como vem (os buffers do TLS fixos, dois de ~16,7 KB), o
handshake gasta de **51 a 66 KB** da RAM de 8 bits livre no momento do IP, e a rede da placa ocupa uns **30 KB** dela
(medido numa CYD com LVGL 9.5: o driver no modo AP e STA, ~14 KB; o servidor da página, ~8 KB; a task do módulo, ~5 KB;
o DNS e a lista de redes, o resto). Sem folga, o mbedTLS falha (`-0x2700` na cadeia, `-0x7F00` no `ssl_setup`) e a
página dizia "sem conexão" de uma rede que funcionava.

Por isso, no IP, o módulo mede a RAM de 8 bits livre (e o maior bloco) contra a folga que o TLS pede
(`devui_wifi_setup_config_t.cloud_room`; 0 é a medida: 72 KB com os buffers fixos, 36 KB com
`CONFIG_MBEDTLS_DYNAMIC_BUFFER`):

- **com folga**, nada muda: a página espera a nuvem e diz "Pronto", com o link de pareamento;
- **sem folga**, a página diz "A placa está na rede" e "siga a tela da placa", a rede da placa fecha logo que a
  página lê isso (10 s no máximo; na hora, sem celular nela) (`CLOSED`), e a placa conecta com a memória dela; o `JOINED` vem quando a nuvem responde. Se ela não responder em 90
  s, vem o `NO_INTERNET`, e a rede da placa abre de novo (com outra senha: `OPEN`), com a página em "sem conexão" para
  escolher outra rede.

Meça a RAM de 8 bits (`heap_caps_get_free_size(MALLOC_CAP_8BIT)`): o `ESP.getFreeHeap()` do Arduino soma uns 40 KB de
IRAM que só aceitam acessos de 32 bits e que o TLS não usa. Num produto com tela e pouca RAM, a
[receita dos buffers dinâmicos](esp32-sem-psram.md) devolve uns 37 KB e mantém o "Pronto" na página. O
`tools/placa-com-tela` do repositório do SDK repete o fluxo inteiro numa CYD, com uma segunda placa no papel do celular,
e é onde estes números foram medidos.

## Segurança

- A senha da rede da placa só aparece na tela do produto (ou na etiqueta): quem não está na frente da placa não entra.
- A página e a API dela só respondem a quem está na rede da placa (o endereço de quem pede é conferido), nunca a
  quem está na rede do cliente. Os pedidos que mudam algo levam um cabeçalho próprio da página, que a página de outro
  site não consegue mandar.
- A página vai em HTTP dentro da rede WPA2 da placa, como o [modo local](modo-local.md). A senha da rede do cliente fica
  só na NVS da placa: nunca vai para o log, para a nuvem nem de volta à página.
- Trocar a rede não troca o dono. Uma placa pareada que reabre a rede deixa quem está na frente dela trocar o Wi-Fi;
  o pareamento continua o mesmo, como para quem tem a placa na mão.
- O nome de uma rede vem de quem estiver por perto: a página o mostra sempre como texto, nunca como HTML.

## Limites

- **Só a família ESP32.** No ESP8266, `DevUIWifi.begin` responde `ESP_ERR_NOT_SUPPORTED`: não há memória para a rede
  da placa e a página ao lado do SDK.
- **2,4 GHz.** A placa só enxerga redes de 2,4 GHz, e a página avisa isso.
- **Rede corporativa** (WPA2-Enterprise) aparece na lista sem poder ser escolhida.
- **O modo local na mesma porta.** Com o [modo local](modo-local.md) ligado, o servidor dele já ocupa a porta 80, e a
  página do Wi-Fi não sobe (o log diz). Use um ou o outro.
- **O iPhone** abre a página numa janela de login de rede, que fecha quando a rede da placa fecha. Por isso o link de
  pareamento se copia, em vez de abrir ali.
- **O canal.** Quando a placa testa a rede escolhida, a rede dela passa para o canal dessa rede, e o celular pode sair dela
  por um instante. A página avisa e volta sozinha quando o celular entra de novo.
