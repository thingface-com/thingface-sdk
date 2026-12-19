// A placa com tela do tools/placa-com-tela (README.md): a configuração de um produto com tela, do primeiro uso ao
// pareamento, com o SDK deste checkout. O que a tela mostra segue o que um produto mostra (o cartão do QR de Wi-Fi, o
// cartão do cadastro, a faixa dos passos e o aviso do alto); a serial faz o papel da câmera e do dedo.
//
// Linhas para o roteiro.py (115200):
//   @ap ssid=.. senha=..        a rede da placa abriu (o que a tela mostra)
//   @wifi <TIPO> ssid=..        cada evento do DevUIWifi (OPEN, PHONE, TRYING, CONNECTED, JOINED, ...)
//   @sta ip=.. | @sta caiu      a estação da placa
//   @nuvem online|offline       @par codigo=.. link=.. | @par pareada     @dono sim|nao
//   @tela aviso=".." cartao=".." passo=N ...    cada vez que o quadro da tela muda
//   @heap livre=.. min=..       a cada 10 s com a rede da placa no ar
// Comandos (AJUDA lista): STATUS, TELA, WIFI ABRIR|FECHAR|ESQUECER, SSID=<rede> e SENHA=<senha> (a rede escolhida,
// como a página), RESET (reset de fábrica da nuvem), ZERAR (reset de fábrica, esquece o Wi-Fi e reinicia: o primeiro
// uso de novo), REINICIAR, LASTRO <KB> (memória presa no boot: o heap de um produto mais pesado).

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_log.h>

#include "config.h"
#include "nuvem.h"
#include "rede.h"
#include "tela.h"

namespace
{
    // O lastro: memória presa de propósito no boot, em blocos de 2 KB, para a placa ficar com o heap de um produto mais
    // pesado (um produto com OTA, banco e fila gasta uns 30 KB a mais que este firmware). LASTRO <KB> guarda na NVS e
    // vale do próximo boot em diante; LASTRO 0 tira.
    constexpr size_t LASTRO_BLOCO = 2048;
    uint16_t lastroKb = 0;

    void prenderLastro()
    {
        Preferences nvs;
        nvs.begin("teste", true);
        lastroKb = nvs.getUShort("lastro", 0);
        nvs.end();
        size_t preso = 0;
        while (preso < (size_t)lastroKb * 1024)
        {
            void *b = malloc(LASTRO_BLOCO);
            if (!b) break;
            memset(b, 0xA5, LASTRO_BLOCO); // tocado: a página não é só reservada
            preso += LASTRO_BLOCO;
        }
        if (lastroKb) LOG("@lastro %u KB pedidos, %u B presos", (unsigned)lastroKb, (unsigned)preso);
    }

    String linha;
    String ssidRecebido;
    String telaVista;

    bool configurando() { return !rede::configurada() || nuvem::semDono(); }

    String aspas(const String &s)
    {
        String o = s;
        o.replace("\"", "'");
        o.replace("\n", " ");
        return "\"" + o + "\"";
    }

    /// O quadro da tela, com a mesma regra de um produto: enquanto a configuração não termina, a tela só mostra ela.
    tela::Quadro quadro()
    {
        tela::Quadro q;
        q.online = nuvem::online();
        const rede::Configuracao w = rede::configuracao();
        const bool wifiAberta = w.aberta;
        const String codigo = nuvem::codigoDePareamento();
        const String link = nuvem::linkDePareamento();
        const bool configurar = configurando();

        // O QR de Wi-Fi só enquanto o Wi-Fi não deu certo: com "pronta" (a nuvem respondeu), a rede da placa ainda fica
        // 10 s no ar para a página dizer "Pronto", mas a tela já passa ao cadastro.
        if (wifiAberta && w.qr.length() && w.passo != rede::Passo::pronta)
        {
            q.cartao.titulo = "CONECTE AO WI-FI";
            q.cartao.texto = "Aponte a camera do celular.";
            q.cartao.linhaA = w.redeDaPlaca;
            q.cartao.linhaB = "Senha:";
            q.cartao.destaque = w.senhaDaPlaca;
            q.cartao.qr = w.qr;
        }
        else if (codigo.length())
        {
            q.cartao.titulo = "CRIE SUA CONTA";
            q.cartao.texto = "Aponte a camera do celular e crie sua conta gratis.";
            q.cartao.linhaB = "Ou digite o codigo:";
            q.cartao.destaque = codigo;
            q.cartao.qr = link;
            q.cartao.qrDireita = true;
        }
        else if (configurar)
        {
            // entre um QR e o outro (a placa entrou no Wi-Fi e espera o código da nuvem)
            q.cartao.titulo = rede::configurada() ? "CRIE SUA CONTA" : "CONECTE AO WI-FI";
            q.cartao.texto = rede::conectada() ? "Conectando a placa ao ThingFace..." : "Preparando a rede da placa...";
            q.cartao.qrDireita = rede::configurada();
        }
        else
        {
            q.pronta1 = q.online ? "PRONTA" : "SEM NUVEM";
            q.pronta2 = String("Rede ") + rede::ssid() + "\n" + nuvem::deviceId();
        }
        if (configurar) q.passoConfig = !rede::configurada() || (wifiAberta && !rede::conectada()) ? 1 : 2;

        // O aviso do Wi-Fi: com a rede da placa no ar, e também com ela fechada antes da nuvem (sem memória para as
        // duas) enquanto a nuvem não responde.
        if (wifiAberta || w.passo == rede::Passo::nuvem)
        {
            switch (w.passo)
            {
            case rede::Passo::celular: q.aviso = "Celular conectado: escolha a rede"; break;
            case rede::Passo::testando: q.aviso = "Testando " + w.redeEscolhida + "..."; break;
            case rede::Passo::nuvem: q.aviso = "Wi-Fi ok: conectando ao ThingFace..."; break;
            case rede::Passo::senhaErrada: q.aviso = "Senha errada em " + w.redeEscolhida; break;
            case rede::Passo::semResposta: q.aviso = w.redeEscolhida + " nao respondeu"; break;
            case rede::Passo::semInternet:
                q.aviso = w.redeEscolhida.length() ? w.redeEscolhida + ": sem conexao com o ThingFace"
                                                   : String("Sem conexao com o ThingFace");
                break;
            case rede::Passo::pronta: q.aviso = "Wi-Fi ok: " + w.redeEscolhida; break;
            default:
                q.aviso = rede::configurada() && !rede::conectada() ? "Wi-Fi fora do ar: use o celular"
                                                                    : "Placa sem Wi-Fi: use o celular";
                break;
            }
        }
        else if (!rede::configurada()) q.aviso = "Placa sem Wi-Fi";
        // a rede guardada sem IP: a placa tenta por 2 minutos antes de abrir a rede dela (e aí é "fora do ar")
        else if (!rede::conectada()) q.aviso = "Conectando ao Wi-Fi...";
        else if (codigo.length()) q.aviso = "Placa sem conta no ThingFace";
        else if (!q.online) q.aviso = "Conectando ao ThingFace...";
        return q;
    }

    void desenhar()
    {
        const tela::Quadro q = quadro();
        tela::desenhar(q);
        // a mesma coisa na serial, uma linha por mudança (sem o texto do QR, que é o da linha @ap ou do @par)
        const String t = "aviso=" + aspas(q.aviso) + " cartao=" + aspas(q.cartao.titulo) + " texto=" +
                         aspas(q.cartao.texto) + " destaque=" + aspas(q.cartao.destaque) +
                         " qr=" + (q.cartao.qr.length() ? (q.cartao.qrDireita ? "link" : "wifi") : "-") +
                         " pronta=" + aspas(q.pronta1) + " passo=" + String(q.passoConfig) +
                         " online=" + String(q.online ? 1 : 0);
        if (t != telaVista)
        {
            telaVista = t;
            LOG("@tela %s", texto(t));
        }
    }

    void status()
    {
        LOG("@status versao=%s device_id=%s", VERSAO_FIRMWARE, nuvem::deviceId());
        LOG("@status wifi=%s conectada=%d ip=%s passo=%s", rede::configurada() ? texto(rede::ssid()) : "-",
            rede::conectada(), rede::conectada() ? texto(rede::ip()) : "-", rede::nomeDe(rede::configuracao().passo));
        LOG("@status nuvem=%s codigo=%s dono=%s livre8=%lu min8=%lu maior8=%lu lastro=%uKB", nuvem::online() ? "online" : "fora",
            nuvem::codigoDePareamento()[0] ? nuvem::codigoDePareamento() : "-",
            nuvem::semDono() ? "nao" : "sim/desconhecido", (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT),
            (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
            (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), (unsigned)lastroKb);
    }

    /// A tela inteira pela serial (RGB565 em hexadecimal, uma linha de pixels por linha de texto): o roteiro.py monta
    /// o PNG. Segura o loop uns 30 s.
    void capturar()
    {
        static uint16_t pixels[tela::LARGURA];
        desenhar();
        tela::atender();
        const esp_log_level_t nivel = esp_log_level_get("*");
        esp_log_level_set("*", ESP_LOG_NONE);
        saidaTravar(); // e as linhas do próprio firmware em outras tasks também esperam
        Serial.printf("TELA %d %d\n", tela::LARGURA, tela::ALTURA);
        for (int16_t y = 0; y < tela::ALTURA; y++)
        {
            tela::lerLinha(y, pixels);
            for (int16_t x = 0; x < tela::LARGURA; x++) Serial.printf("%04x", pixels[x]);
            Serial.println();
        }
        Serial.println("FIM");
        saidaSoltar();
        esp_log_level_set("*", nivel);
    }

    void comando(const String &c)
    {
        // A rede escolhida: SSID= e depois SENHA= (o valor vai até o fim da linha). A senha nunca volta pela serial.
        if (c.startsWith("SSID="))
        {
            ssidRecebido = c.substring(5);
            LOG("@cmd ssid recebido; mande SENHA=");
            return;
        }
        if (c.startsWith("SENHA="))
        {
            if (!ssidRecebido.length())
            {
                LOG("@cmd erro mande SSID= antes");
                return;
            }
            rede::escolher(ssidRecebido, c.substring(6));
            ssidRecebido = "";
            return;
        }
        String m = c;
        m.trim();
        m.toUpperCase();
        if (m == "STATUS") status();
        else if (m == "TELA") capturar();
        else if (m == "WIFI ABRIR") rede::abrir();
        else if (m == "WIFI FECHAR") rede::fechar();
        else if (m == "WIFI ESQUECER") rede::esquecer();
        else if (m == "REINICIAR") ESP.restart();
        else if (m.startsWith("LASTRO"))
        {
            const long kb = m.substring(6).toInt();
            if (kb >= 0 && kb <= 150)
            {
                Preferences nvs;
                nvs.begin("teste", false);
                nvs.putUShort("lastro", (uint16_t)kb);
                nvs.end();
                LOG("@cmd lastro %ld KB a partir do proximo boot (agora: %u KB)", kb, (unsigned)lastroKb);
            }
            else LOG("@cmd lastro: de 0 a 150 KB");
        }
        else if (m == "RESET")
        {
            if (nuvem::resetDeFabrica())
            {
                delay(1000);
                ESP.restart();
            }
        }
        else if (m == "ZERAR")
        {
            // o reset de fábrica primeiro, com a placa ainda online: ele avisa a nuvem (UNPAIR) e a placa não fica órfã
            // na conta que a pareou; só depois o Wi-Fi é esquecido (esquecer antes derrubava a conexão, e o reset ia
            // offline, sem o aviso)
            nuvem::resetDeFabrica();
            delay(1000);
            rede::esquecer();
            delay(300);
            ESP.restart();
        }
        else if (m.length())
            LOG("@cmd comandos: STATUS, TELA, WIFI ABRIR|FECHAR|ESQUECER, SSID=<rede> e SENHA=<senha>, RESET, ZERAR, "
                "REINICIAR, LASTRO <KB>");
    }

    void serial()
    {
        while (Serial.available())
        {
            const char ch = (char)Serial.read();
            if (ch == '\n' || ch == '\r')
            {
                if (linha.length()) comando(linha);
                linha = "";
            }
            else if (linha.length() < 160)
            {
                linha += ch;
            }
        }
    }
}

void setup()
{
    Serial.begin(115200);
    saidaIniciar();
    LOG("\n@boot placa-com-tela %s", VERSAO_FIRMWARE);
    prenderLastro();
    for (const uint8_t pino : {PINO_LED_VERMELHO, PINO_LED_VERDE, PINO_LED_AZUL})
    {
        pinMode(pino, OUTPUT);
        digitalWrite(pino, HIGH);
    }
    tela::iniciar();
    desenhar();
    tela::atender();
    rede::iniciar();
    nuvem::iniciar();
    // a placa que sobe sem Wi-Fi guardado nunca chegou à nuvem: ainda não tem dono
    if (!rede::configurada()) nuvem::marcarSemDono();
    status();
}

void loop()
{
    serial();
    tela::atender();
    rede::manter();
    nuvem::atender();
    // a tela a cada 50 ms: o quadro é montado com String, e a cada 10 ms ele picava o heap à toa
    static unsigned long desenhadoEm = 0;
    if (millis() - desenhadoEm >= 50)
    {
        desenhadoEm = millis();
        desenhar();
    }
    delay(10);
}
