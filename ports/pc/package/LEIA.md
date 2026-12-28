# ThingFace SDK @VERSAO@ para @SISTEMA@

Um programa vira um dispositivo do ThingFace, como uma placa. A biblioteca traz o OpenSSL @OPENSSL@ dentro dela e não mostra nada
dele: o programa pode usar outro.

- `include/devui.h`: a API, com o contrato de cada função; `include/devui_file.h`: envio de arquivos;
  `include/devui/`: o que o cabeçalho do `devui contract gen` inclui.
- Linux: `lib/libdevui.so` (glibc 2.31 ou mais nova) e `lib/pkgconfig/devui.pc`.

      cc programa.c $(PKG_CONFIG_PATH=lib/pkgconfig pkg-config --cflags --libs devui) -Wl,-rpath,'$ORIGIN/lib' -o programa

- Windows: `bin/devui.dll` ao lado do programa, e `lib/devui.lib` na ligação, com `DEVUI_SHARED` definido.

      cl /DDEVUI_SHARED /I include programa.c lib\devui.lib

Guia: https://thingface.com/docs/sdk-de-computador/ · Licenças: `LICENSE`, `NOTICE`, `OpenSSL-LICENSE.txt` e a pasta `third_party`.

Uma correção de segurança do OpenSSL ou da biblioteca do canal direto (libdatachannel) chega numa versão nova desta biblioteca: acompanhe as versões do SDK.
