# Olá mundo (F1 T2.9, T2.14)

O "olá mundo" do §6.3 do escopo, copiado tal qual em `main/hello.c` (só os `#include` de cima são do arquivo): o
dispositivo devolve à página o que ela manda. O Wi-Fi é do app (`main/wifi_connect.c`), e a página de `main/web/` vai
para a flash por `devui_add_bundle(web)` no `main/CMakeLists.txt`; como o `DEVUI_CONFIG_DEFAULT()` não cita bundle, o
SDK usa o que o build embutiu.

**O SDK entra só pela dependência declarada** (`main/idf_component.yml`, `thingface/devui`), sem
`EXTRA_COMPONENT_DIRS`: é o projeto que consome o componente como o ESP Component Registry o publica. Aqui o
`override_path` aponta para o componente deste repositório, para o exemplo compilar a versão em que ele está; um app
próprio fica só com o nome e a versão.

## Compilar

O Wi-Fi e um endpoint de teste ficam em `sdkconfig.local` (fora do git), e as raízes desse endpoint em
`devui_roots.pem` (também fora do git):

```
CONFIG_HELLO_WIFI_SSID="rede"
CONFIG_HELLO_WIFI_PASSWORD="senha"
CONFIG_DEVUI_ENDPOINT_TEST=y
CONFIG_DEVUI_ENDPOINT_HOST="192.168.1.50"
CONFIG_DEVUI_ENDPOINT_PORT=27443
CONFIG_DEVUI_ENDPOINT_ROOTS="devui_roots.pem"
```

```
idf.py -B build/esp32c6 -D IDF_TARGET=esp32c6 -D SDKCONFIG=build/esp32c6/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

Sem `CONFIG_DEVUI_ENDPOINT_TEST`, o build é de release (`CONFIG_DEVUI_TRUST_RELEASE`, o padrão de um produto, F1
T2.10): `gw-v1.thingface.com:443` e só as raízes e as chaves de ordens de produção, fixadas no SDK. Elas saíram da
cerimônia da raiz de produção (TM.8, 19/11/2026) e ficam em `trust/release/` do componente.

## O lock

O `dependencies.lock` vai para a pasta do build, porque cita o SDK pelo caminho absoluto do `override_path`. O que o
build resolve do Registry e do IDF é conferido contra `components.pinned` por `tools/check_lock.py`: um componente que
muda de versão sem pedido reprova (a lição do `idf_component.yml` de um produto anterior). O CI
(`tools/ci_idf_hello.sh`) compila este projeto contra o componente do repositório e contra o pacote de
`tools/pack_component.py`, e confere o lock e a ausência dos ganchos de teste.
