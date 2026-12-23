# Canal direto: vídeo e arquivos sem passar pela nuvem

Com o canal direto, a página de um dispositivo e o programa que roda no computador dele trocam dados **direto entre si**, por
WebRTC. A nuvem confere quem pode, apresenta os dois e sai do caminho. Serve para o que não cabe nas mensagens comuns: vídeo ao
vivo, arquivos grandes, um sinal com milhares de amostras por segundo.

- Mensagens inteiras de até 4 MB, nos dois sentidos, sem gastar a franquia de mensagens do plano.
- Não há porta a abrir no roteador, nem IP fixo, nem endereço para divulgar.
- O conteúdo vai cifrado de ponta a ponta entre o navegador e o programa.

Existe no [SDK do computador](sdk-de-computador.md) (Linux e Windows), desde a versão 1.30.0. As placas não têm o canal direto.

## No programa, em C

```c
static void no_canal(const devui_direct_event_t *e, void *ctx)
{
    switch (e->type) {
    case DEVUI_DIRECT_OPEN:
        /* a página chegou; com e->reopened, a conexão foi refeita: recomece (num vídeo, do próximo keyframe) */
        devui_direct_send(e->channel, 1, "olá", 4, DEVUI_TEXT);
        break;
    case DEVUI_DIRECT_MESSAGE:
        if (e->flags & DEVUI_REQUEST) {
            devui_direct_reply(e->channel, e->id, e->data, e->len, 0);
        }
        break;
    case DEVUI_DIRECT_ROOM:  /* há lugar de novo na fila de e->stream */
    case DEVUI_DIRECT_CLOSE: /* acabou; e->reason diz por quê */
        break;
    }
}

devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
/* ... */
cfg.direct = true;
devui_on_direct(no_canal, NULL);
devui_start(&cfg);
```

O callback roda numa thread do canal, separada da do SDK: ele pode demorar sem segurar a conexão com a nuvem. Enquanto isso, os
outros canais esperam por ele.

## No programa, em Rust

Com a feature `direct` da crate `devui-pc`, que compila a biblioteca de WebRTC junto (precisa de um compilador C++17: GCC 10,
Clang ou Visual Studio 2019, ou mais novos):

```rust
devui::direct::on_event(Some(Box::new(|e| match e {
    devui::direct::Event::Open { channel, .. } => {
        let _ = devui::direct::send(channel, 1, "olá".as_bytes(), devui::TEXT);
    }
    devui::direct::Event::Message(m) if m.is_request() => {
        let _ = m.reply(m.data(), 0);
    }
    _ => {}
})));
cfg.direct = true;
```

O exemplo completo é [`direto.rs`](../bindings/rust/devui-pc/examples/direto.rs), com a
[página dele](../examples/computador/direto.html): um gráfico de 1.000 amostras por segundo e o download dos arquivos de uma pasta.

## Na página

```js
import { connect } from '/_devui/v1.js';

const dev = await connect();
if (dev.canDirect) {
  const canal = await dev.direct();
  canal.on('message', (m) => desenhar(m.stream, m.data)); // ArrayBuffer, ou texto
  canal.on('state', (s) => mostrar(s.state));             // 'open', 'reconnecting' ou 'closed'
  await canal.send({ camera: 2 });                        // no fluxo 0
  const arquivo = await canal.request('foto.jpg');        // a resposta do programa, até 4 MB
}
```

Numa página de aplicação, é o mesmo em cada dispositivo: `app.device('servidor').direct()`.

Se a conexão cair, o canal se refaz sozinho. O estado passa por `reconnecting` e volta a `open` com `reopened: true`: o que estava
a caminho se perdeu.

`canal.info()` diz o caminho (`direct` ou `turn`), a ida e volta em milissegundos, os bytes por segundo que chegam e `sameNetwork`.

## Fluxos, pedidos e filas

- **16 fluxos ao vivo, de 0 a 15.** Cada um chega em ordem. Os fluxos se revezam: um arquivo grande no fluxo 3 não segura o vídeo
  do fluxo 1. O fluxo 0 passa à frente de todos: use-o para os comandos.
- **Os pedidos (`request`) vão por uma conexão à parte**, para um download não atrasar o que é ao vivo. Até 16 esperam a resposta
  ao mesmo tempo; os outros aguardam a vez.
- **Cada fluxo tem uma fila no programa.** Cheia, o `devui_direct_send` responde `DEVUI_E_NO_MEM`, e um `DEVUI_DIRECT_ROOM` avisa
  quando há lugar. `devui_direct_limit` muda o tamanho dela.
- **Quem decide o que descartar é o programa.** Num vídeo, confira `age_ms` em `devui_direct_info`: se a fila está velha, chame
  `devui_direct_flush` e recomece do próximo keyframe. A imagem pula, em vez de ficar atrasada.

## Quem pode abrir

O dono, os operadores e os leitores do dispositivo. O programa recebe o papel em cada evento (`role`), e **é ele quem recusa** o que
um papel não pode fazer.

- **Um leitor recebe, mas não manda**, a não ser que o programa ligue `DEVUI_OPT_READER_DATA`.
- **Um convidado por link** só abre o canal se o dono marcou "Permitir a conexão direta com o dispositivo" ao criar o link.
- **Uma página pública** nunca abre.
- **Acesso retirado, canal fechado na hora**, mesmo com dados correndo. Se a nuvem ficar fora do ar, o canal segue por até 2 minutos
  e então fecha.
- No **modo cofre**, o canal direto ainda não existe.

**Os dois lados veem o endereço IP um do outro.** É assim que uma conexão direta funciona. Por isso a permissão do link de convidado
nasce desligada.

## Quando a rede não deixa

A maior parte das redes deixa os dois se falarem. Algumas não, como certas redes de empresa e de celular. Nesse caso os dados
passam por um servidor de passagem (TURN), ainda cifrados, e contam numa cota do mês:

| Plano | Pelo servidor de passagem, por mês |
|---|---|
| Grátis | não tem: só a conexão direta |
| Maker | 10 GB |
| Profissional | 50 GB |
| Fabricante | 1 GB por dispositivo ativo |

Acabada a cota, a conexão direta continua funcionando, e não há cobrança a mais. O que vai direto não conta em nada.

O computador do programa precisa poder sair para a internet por **UDP**. Se a rede dele bloqueia o UDP, o canal não abre.

`dev.direct()` é recusado com um `DevuiError`, e o `code` diz o motivo:

| `code` | O que houve |
|---|---|
| `DIRECT_UNSUPPORTED` | o programa não ligou o canal, ou o navegador não tem WebRTC |
| `DIRECT_FORBIDDEN` | este acesso não pode (um convidado sem a permissão) |
| `DIRECT_BLOCKED` | as redes não deixaram os dois se falarem |
| `DIRECT_QUOTA` | só passaria pelo servidor, e a cota do mês acabou |
| `OFFLINE`, `TIMEOUT`, `RATE_LIMITED`, `UNAVAILABLE` | não agora: tente de novo daqui a pouco |

**Na mesma casa que o dispositivo**, o Chrome pode perguntar se o site acessa a rede local. Quem recusa acaba passando pelo servidor.
Quando isso acontece, `canal.info().sameNetwork` vem verdadeiro: use-o para explicar à pessoa o que liberar.

## Contêiner, máquina virtual e WSL

Num contêiner com rede própria, o programa só conhece o endereço interno dele. Escolha uma porta, publique-a e diga por onde ele é
alcançado:

```c
cfg.direct_port = 40000;               /* uma porta UDP só, para todos os canais */
cfg.direct_address = "192.168.0.10";   /* o endereço da máquina, na rede da casa */
```

```sh
docker run -p 40000:40000/udp ...
```

Sem isso o canal costuma abrir do mesmo jeito, mas quem está na mesma rede pode dar uma volta pela internet, ou pelo servidor.

## O que ele não faz

- Não é uma faixa de vídeo do WebRTC: o programa manda os bytes que quiser, e a página os decodifica (com `VideoDecoder`, por
  exemplo).
- Não guarda nada: o que é mandado com a conexão caída se perde.
- Não liga duas páginas, nem dois programas, entre si.
