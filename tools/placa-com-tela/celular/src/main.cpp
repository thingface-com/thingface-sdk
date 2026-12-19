// O "celular falso" (tools/placa-com-tela, README.md): entra na rede da placa em teste e usa a página dela como a
// página do celular usa (ports/esp-idf/devui_wifi/page/index.html): a lista de redes, o formulário da rede escolhida e
// a consulta do estado, de 1 em 1 s enquanto "tentando" e de 3 em 3 s em "sem_internet".
//
// Cada coisa vista sai numa linha que começa com @, para o roteiro.py:
//   @cel wifi conectado ip=... canal=...        @cel wifi caiu motivo=...
//   @cel http <rota> <status> <ms> <corpo>      @estado <o JSON do /api/estado, quando muda>
//
// Comandos (115200, uma linha cada):
//   ENTRAR <rede> <senha>   entra na rede da placa (o nome e a senha que a tela mostra)
//   SAIR                    sai dela
//   PORTAL                  o teste de conectividade de um Android (http://connectivitycheck.gstatic.com/generate_204)
//   PAGINA                  GET / (o tamanho da página)
//   REDES                   GET /api/redes até a busca terminar (15 s no máximo)
//   ATUALIZAR               POST /api/atualizar
//   SSID=<rede>  e depois  SENHA=<senha>   POST /api/conectar, e passa a acompanhar o estado
//   ACOMPANHAR 0|1          liga ou desliga a consulta do estado
//   STATUS
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>

namespace
{
    String linha;
    String ssidEscolhido;
    bool acompanhar = false;
    unsigned long proximaConsulta = 0;
    String ultimoEstado;
    bool estavaConectado = false;
    volatile int motivoQueda = -1;
    const char *const PLACA = "http://192.168.4.1";

    void aoWifi(arduino_event_id_t ev, arduino_event_info_t info)
    {
        if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) motivoQueda = info.wifi_sta_disconnected.reason;
    }

    String encode(const String &s)
    {
        String o;
        const char *hex = "0123456789ABCDEF";
        for (size_t i = 0; i < s.length(); i++)
        {
            const uint8_t c = (uint8_t)s[i];
            if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
            else
            {
                o += '%';
                o += hex[c >> 4];
                o += hex[c & 15];
            }
        }
        return o;
    }

    /// Um pedido à placa: a linha @cel http com o status, o tempo e o começo do corpo. Devolve o status (negativo: o
    /// erro do HTTPClient) e o corpo em `corpo`.
    int pedir(const char *metodo, const String &url, const String &envio, String &corpo, bool logar = true,
              String *location = nullptr)
    {
        HTTPClient http;
        http.setTimeout(4000);
        http.setConnectTimeout(3000);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        const char *quero[] = {"Location"};
        http.collectHeaders(quero, 1);
        const unsigned long t0 = millis();
        if (!http.begin(url))
        {
            Serial.printf("@cel http %s %s -1 0 begin recusou\n", metodo, url.c_str());
            return -1;
        }
        int st;
        if (strcmp(metodo, "POST") == 0)
        {
            http.addHeader("Content-Type", "application/x-www-form-urlencoded");
            http.addHeader("X-Devui-Wifi", "1");
            st = http.POST(envio);
        }
        else
        {
            st = http.GET();
        }
        corpo = st > 0 ? http.getString() : String(HTTPClient::errorToString(st));
        if (location) *location = http.header("Location");
        http.end();
        if (logar)
        {
            String c = corpo;
            c.replace("\n", " ");
            // a lista de redes inteira (até 1600 B): o roteiro procura a rede escolhida nela
            const size_t teto = url.endsWith("/api/redes") ? 1700 : 300;
            if (c.length() > teto) c = c.substring(0, teto) + "...";
            Serial.printf("@cel http %s %s %d %lu %s\n", metodo, url.c_str(), st, millis() - t0, c.c_str());
        }
        return st;
    }

    void entrar(const String &args)
    {
        const int sp = args.indexOf(' ');
        if (sp <= 0)
        {
            Serial.println("@cel erro use ENTRAR <rede> <senha>");
            return;
        }
        const String rede = args.substring(0, sp), senha = args.substring(sp + 1);
        WiFi.disconnect(true);
        delay(100);
        WiFi.mode(WIFI_STA);
        WiFi.setAutoReconnect(true); // como um celular: volta sozinho à rede depois de uma queda
        WiFi.begin(rede.c_str(), senha.c_str());
        Serial.printf("@cel entrando %s\n", rede.c_str());
    }

    void redes()
    {
        const unsigned long fim = millis() + 15000;
        String corpo;
        while (millis() < fim)
        {
            const int st = pedir("GET", String(PLACA) + "/api/redes", "", corpo);
            if (st == 200 && corpo.indexOf("\"buscando\"") < 0) return;
            delay(1500);
        }
        Serial.println("@cel erro a busca de redes nao terminou em 15 s");
    }

    void consultar()
    {
        String corpo;
        const int st = pedir("GET", String(PLACA) + "/api/estado", "", corpo, false);
        if (st != 200)
        {
            if (ultimoEstado != "erro")
            {
                Serial.printf("@estado erro %d %s\n", st, corpo.c_str());
                ultimoEstado = "erro";
            }
            proximaConsulta = millis() + 1500; // a página tenta de novo em 1,5 s
            return;
        }
        if (corpo != ultimoEstado)
        {
            Serial.printf("@estado %s\n", corpo.c_str());
            ultimoEstado = corpo;
        }
        // os intervalos da página: 1 s tentando (e pronto sem o link), 3 s sem internet
        proximaConsulta = millis() + (corpo.indexOf("\"sem_internet\"") >= 0 ? 3000 : 1000);
    }

    void comando(const String &c)
    {
        if (c.startsWith("SSID="))
        {
            ssidEscolhido = c.substring(5);
            Serial.println("@cel ok ssid; mande SENHA=");
            return;
        }
        if (c.startsWith("SENHA="))
        {
            if (!ssidEscolhido.length())
            {
                Serial.println("@cel erro mande SSID= antes");
                return;
            }
            String corpo;
            pedir("POST", String(PLACA) + "/api/conectar", "s=" + encode(ssidEscolhido) + "&p=" + encode(c.substring(6)),
                  corpo);
            ssidEscolhido = "";
            acompanhar = true;
            ultimoEstado = "";
            proximaConsulta = 0;
            return;
        }
        String m = c;
        m.trim();
        String up = m;
        up.toUpperCase();
        String corpo;
        if (up.startsWith("ENTRAR ")) entrar(m.substring(7));
        else if (up == "SAIR")
        {
            acompanhar = false;
            WiFi.disconnect(true);
            Serial.println("@cel saiu");
        }
        else if (up == "PORTAL")
        {
            String onde;
            const int st = pedir("GET", "http://connectivitycheck.gstatic.com/generate_204", "", corpo, true, &onde);
            Serial.printf("@cel portal %d location=%s\n", st, onde.c_str());
        }
        else if (up == "PAGINA")
        {
            const int st = pedir("GET", String(PLACA) + "/", "", corpo, false);
            Serial.printf("@cel pagina %d %u bytes\n", st, (unsigned)corpo.length());
        }
        else if (up == "REDES") redes();
        else if (up == "ATUALIZAR") pedir("POST", String(PLACA) + "/api/atualizar", "", corpo);
        else if (up.startsWith("ACOMPANHAR"))
        {
            acompanhar = up.endsWith("1");
            ultimoEstado = "";
            Serial.printf("@cel acompanhar %d\n", acompanhar);
        }
        else if (up == "STATUS")
            Serial.printf("@cel status wifi=%s ip=%s canal=%d rssi=%d acompanhar=%d heap=%u\n",
                          WiFi.isConnected() ? WiFi.SSID().c_str() : "-", WiFi.localIP().toString().c_str(),
                          (int)WiFi.channel(), (int)WiFi.RSSI(), acompanhar, (unsigned)ESP.getFreeHeap());
        else if (m.length())
            Serial.println("@cel comandos: ENTRAR <rede> <senha>, SAIR, PORTAL, PAGINA, REDES, ATUALIZAR, SSID=, SENHA=, "
                           "ACOMPANHAR 0|1, STATUS");
    }
}

void setup()
{
    Serial.begin(115200);
    WiFi.onEvent(aoWifi);
    WiFi.persistent(false); // nada na flash: cada teste diz a rede
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(true);
    Serial.println("@cel pronto");
}

void loop()
{
    while (Serial.available())
    {
        const char ch = (char)Serial.read();
        if (ch == '\n' || ch == '\r')
        {
            if (linha.length()) comando(linha);
            linha = "";
        }
        else if (linha.length() < 200)
        {
            linha += ch;
        }
    }

    const bool agora = WiFi.isConnected();
    if (agora != estavaConectado)
    {
        estavaConectado = agora;
        if (agora)
            Serial.printf("@cel wifi conectado ip=%s canal=%d\n", WiFi.localIP().toString().c_str(), (int)WiFi.channel());
        else Serial.printf("@cel wifi caiu motivo=%d\n", (int)motivoQueda);
    }
    if (acompanhar && agora && (long)(millis() - proximaConsulta) >= 0) consultar();
    delay(20);
}
