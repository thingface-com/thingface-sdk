# Um programa como dispositivo (Linux e Windows)

Um programa em C, num computador, que é um dispositivo do ThingFace: mostra o código de pareamento no terminal, responde à
página e conta há quanto tempo está no ar. O mesmo código roda no terminal, num contêiner, como serviço do systemd e como
serviço do Windows. Em Rust, o equivalente é
[`bindings/rust/devui-pc/examples/servidor.rs`](../../bindings/rust/devui-pc/examples/servidor.rs).

O guia, com o que a pasta de dados guarda e o que muda em relação a uma placa, é
[O SDK no computador](../../docs/sdk-de-computador.md).

## No Linux

Baixe o pacote do seu sistema na página da versão
([as versões](https://github.com/thingface-com/thingface-sdk/releases)) e abra-o ao lado do `ola.c`:

```sh
mkdir sdk && tar xzf thingface-sdk-*-linux-x64.tar.gz -C sdk --strip-components=1
gcc -Isdk/include ola.c -Lsdk/lib -ldevui -Wl,-rpath,'$ORIGIN/sdk/lib' -o ola
./ola dados
```

O terminal mostra o código e o link. Abra o link, entre na sua conta e o programa vira um dispositivo dela. Passe a chave
do seu produto (`pk_...`) como segundo argumento, e a página que abre é a do produto.

## No Windows

Com o "x64 Native Tools Command Prompt" do Visual Studio e o `.zip` aberto em `sdk`:

```bat
cl /utf-8 /DDEVUI_SHARED /I sdk\include ola.c /link sdk\lib\devui.lib advapi32.lib
copy sdk\bin\devui.dll .
ola dados
```

O `CMakeLists.txt` desta pasta serve aos dois sistemas: `cmake -B build -DDEVUI=<a pasta do pacote> && cmake --build build`.

## Num contêiner

Com o pacote do Linux aberto em `./sdk`:

```sh
docker compose up --build
```

O dispositivo mora no volume `dados`. Recriar o contêiner mantém o dispositivo; apagar o volume cria outro, que precisa ser
pareado de novo.

## Como serviço no Linux

```sh
sudo install -D -m 755 ola /usr/local/lib/ola/ola
sudo mkdir -p /usr/local/lib/ola/sdk/lib && sudo cp -a sdk/lib/libdevui.so* /usr/local/lib/ola/sdk/lib/
sudo install -m 644 ola.service /etc/systemd/system/ola.service
sudo systemctl daemon-reload && sudo systemctl enable --now ola
journalctl -u ola -f
```

O código de pareamento sai no `journalctl`. A pasta de dados é `/var/lib/ola`, que o systemd cria só para o serviço.

## Como serviço no Windows

Num PowerShell de administrador, na pasta do `ola.exe` e da `devui.dll`:

```powershell
New-Item -ItemType Directory "C:\Program Files\Ola"
Copy-Item ola.exe, devui.dll "C:\Program Files\Ola"
$conta = New-Object PSCredential("NT AUTHORITY\LocalService", (New-Object SecureString))
New-Service ola '"C:\Program Files\Ola\ola.exe" --servico "C:\ProgramData\ola"' -StartupType Automatic -Credential $conta
Start-Service ola
```

Ponha o programa em `Program Files`, onde só um administrador grava. Numa pasta solta em `C:\`, qualquer usuário da máquina
trocaria a `devui.dll` e rodaria código como o serviço. A conta `LocalService` tem poucos privilégios. Sem `-Credential`, o
serviço rodaria como o próprio sistema.

A pasta de dados é criada pelo serviço, só para a conta dele. No Windows, ela só abre para o usuário que a criou: uma pasta
criada por você no terminal não abre para o serviço. Um serviço também não tem terminal, então o código de pareamento precisa
sair por outro caminho, como um arquivo ou a tela do seu instalador.
