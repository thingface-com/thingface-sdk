# Exemplo "Atualização remota" (OTA, P87)

A placa recebe uma versão nova do firmware pela nuvem, com o `devui_ota`, e mostra os três ganchos do app: a página tem
um interruptor "ocupado" (um produto no meio de uma venda, de uma dose, de uma impressão), e enquanto ele está ligado a
placa adia a oferta e, se a imagem nova já estiver pronta, só reinicia quando ficar livre. A imagem nova só fica se a
task do app estiver viva. O guia é o [Atualização remota de firmware](../../docs/ota.md).

## Os ganchos

| Gancho | O que o exemplo faz |
|---|---|
| `on_offer` | ocupado: `DEVUI_OTA_DEFER`, e a nuvem oferece de novo um minuto depois; livre: `DEVUI_OTA_ACCEPT` |
| `on_ready` | ocupado: `DEVUI_OTA_RESTART_LATER`, e a task do app chama `devui_ota_restart_now()` quando a página o libera; livre: `DEVUI_OTA_RESTART_NOW` |
| `is_healthy` | só `true` se a task do app rodou nos últimos 5 s; senão a placa volta à imagem anterior |

Os três rodam na task do SDK e só leem variáveis atômicas (`main/main.c`).

## As mensagens

- Da página, por pedido: `{"ocupado":true}` ou `{"ocupado":false}`; a resposta é o estado com `"ok":true`.
- Da placa, marcada como estado: `{"versao":"0.1.0","particao":"ota_0","ota":true,"fase":"ociosa","ocupado":false,
  "reinicio_pendente":false}`, a uma aba quando ela abre e a todas depois de cada mudança e a cada passo do OTA
  (`fase`: `ociosa`, `baixando`, `pronta`, `confirmando`).

## Compilar

Como os outros exemplos, é um build de release (o perfil padrão do SDK: `gw-v1.thingface.com:443` e as raízes de
produção; o de desenvolvimento do serviço, que aceita um gateway de teste, é o `sdkconfig.dev`). O Wi-Fi e a chave de
firmware do produto ficam em `sdkconfig.local` (fora do git):

```
CONFIG_EXAMPLE_WIFI_SSID="rede"
CONFIG_EXAMPLE_WIFI_PASSWORD="senha"
CONFIG_DEVUI_OTA_KEY_1="<a Chave pública (hex) do portal, 64 caracteres>"
```

Sem a chave o exemplo compila e roda sem OTA (o log diz por quê). Dentro de `examples/ota`:

```
idf.py -B build/esp32s3 -D IDF_TARGET=esp32s3 -D SDKCONFIG=build/esp32s3/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

Na P4, que não tem rádio, o Wi-Fi vem do C6 da placa pelo ESP-Hosted, como no `examples/led`: o `main/idf_component.yml`
traz o `esp_hosted` e o `esp_wifi_remote` só para esse alvo, e o `sdkconfig.defaults.esp32p4` é o da placa de teste
(Guition JC-ESP32P4-M3).

`-D OTA_VERSION=0.1.1` compila outra versão sem editar o `CMakeLists.txt`: é a que a release leva e a que o portal
mostra. A primeira gravação é por cabo (`idf.py flash`), e ela grava o bootloader com o rollback ligado
(`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, no `sdkconfig.defaults`): o OTA nunca atualiza o bootloader. Depois de um
OTA, grave por cabo com `idf.py erase-otadata flash` (o `idf.py flash` completo também apaga o `otadata`; o `app-flash`
não, e a placa continuaria na imagem do OTA).

O `sdkconfig.defaults` é o dos outros exemplos com uma linha a menos: a curva P-384 fica ligada, porque as raízes do
armazenamento do firmware (Cloudflare R2) são P-384. `sdkconfig.ca_minimo` liga a opção do pacote mínimo de CAs
(`CONFIG_DEVUI_OTA_CA_MINIMAL`), ~63 KB menor e com o risco que o guia descreve.

## Atualizar

1. Pareie a placa e ponha-a no produto (Frota), num plano pago.
2. Compile outra versão (`-D OTA_VERSION=0.1.1`) e suba o `build/<alvo>/devui_ota_exemplo.bin` em Produto > Firmware.
3. Dispare a implantação para a placa. Com a página aberta, a fase passa por `baixando`, `pronta` e, depois do
   reinício, `confirmando`; um minuto depois a versão nova está confirmada, e o portal mostra `aplicada`.
4. Para ver o rollback, publique o veneno (`tools/medicao/ota/veneno`): a placa reinicia nele, cai em panic e volta à
   versão anterior, e o portal mostra `revertida`.

## Tamanho

`examples/ota`, ESP-IDF 5.5.5, 15/11/2026, sem chave no `sdkconfig`: o app tem 1.075.216 B no ESP32, 1.154.928 B no
C3, 1.078.880 B no S3, 1.223.600 B no C6 e 1.099.824 B na P4, com o pacote completo de CAs; com o mínimo (14/11, só
ESP32, C3 e S3), 1.012.512 B, 1.092.944 B e 1.017.040 B. A tabela do SDK dá 1.966.080 B a cada slot.

## Sem porta aberta

O exemplo só usa o Wi-Fi em modo estação e só abre conexões de saída: a do SDK e, durante um OTA, o download HTTPS.
Nenhum ponto de acesso nem servidor local (`tests/test_examples.py`).
