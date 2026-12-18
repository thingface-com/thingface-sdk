# Exemplo "Wi-Fi pelo celular"

A placa entra no Wi-Fi da casa pelo celular, sem cabo, sem computador e sem instalar app. Sem rede guardada, ela abre
uma rede própria (com senha) e imprime na serial o QR de Wi-Fi dela; o celular que lê o QR entra na rede, a página da
placa abre sozinha, a pessoa escolhe a rede da casa na lista e digita a senha. Online, a placa pede o código de
pareamento e imprime o link como QR também. O guia completo está em
[Wi-Fi pelo celular](../../docs/wifi-pelo-celular.md).

## O que o exemplo usa

- `devui_wifi`: a rede da placa, a página e o teste da rede escolhida. Com ele, quem cuida do Wi-Fi da estação é o
  SDK: o exemplo não chama `exemplo_wifi_start` nem `esp_wifi_connect`.
- `devui_qr`: os dois QR na serial, em caracteres (`devui_qr_print`). Um produto com tela desenha a matriz de
  `devui_qr_encode` nela.

## Compilar e gravar

```
idf.py -B build/esp32 -D IDF_TARGET=esp32 -D SDKCONFIG=build/esp32/sdkconfig build flash monitor
```

Na primeira vez (ou depois de apagar a flash), a serial mostra o QR da rede da placa. Aponte a câmera do celular para
ele, toque em "Entrar na rede" e espere a página abrir. A rede da placa usa 2,4 GHz, e a rede da casa também precisa
ser de 2,4 GHz.

## Os comandos da serial

No monitor da serial, uma linha por comando, no lugar dos botões de um produto:

- `abrir`: abre a rede da placa agora (`devui_wifi_setup_open`), também com a placa online;
- `fechar`: fecha a rede da placa (`devui_wifi_setup_close`);
- `esquecer`: esquece a rede guardada e abre a rede da placa (`devui_wifi_setup_forget`), como no primeiro uso.

## O que olhar

- A página do celular: a lista de redes, a senha, "Conectando" e "Pronto".
- A serial: `testando a rede`, `na rede ... e na nuvem` e, em seguida, o QR do link de pareamento.
- Desligue o roteador por mais de 2 minutos: a placa abre a rede dela de novo e continua tentando a da casa a cada
  60 s (enquanto nenhum celular estiver na rede da placa). Ligue o roteador: a placa volta para ele e fecha a rede dela.
