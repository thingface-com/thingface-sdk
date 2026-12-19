#include "rede.h"

#include <DevUI.h>
#include <DevUIWifi.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_wifi.h>

#include "config.h"

namespace rede
{
    namespace
    {
        // O estado que o callback do SDK escreve (na task dele) e o loop lê: em vetores fixos, sob a trava.
        portMUX_TYPE trava = portMUX_INITIALIZER_UNLOCKED;
        struct Copia
        {
            bool aberta = false;
            Passo passo = Passo::fechada;
            char redeDaPlaca[33] = "";
            char senhaDaPlaca[DEVUI_WIFI_PASS_BUF] = "";
            char qr[96] = "";
            char redeEscolhida[33] = "";
        } copia;
        volatile bool temRede = false;
        bool estavaConectada = false;
        unsigned long heapLogadoEm = 0;

        // Cada evento do SDK, na ordem, para a serial (o loop imprime; o callback não pode demorar).
        struct Evento
        {
            uint8_t tipo;
            int8_t phones;
            char ssid[33];
            char ap[33];
            char senha[DEVUI_WIFI_PASS_BUF];
            uint32_t ms;
        };
        QueueHandle_t fila = nullptr;

        void copiar(char *destino, size_t n, const char *origem) { strlcpy(destino, origem ? origem : "", n); }

        const char *tipoDe(int k)
        {
            switch (k)
            {
            case DEVUI_WIFI_SETUP_OPEN: return "OPEN";
            case DEVUI_WIFI_SETUP_PHONE: return "PHONE";
            case DEVUI_WIFI_SETUP_TRYING: return "TRYING";
            case DEVUI_WIFI_SETUP_WRONG_PASSWORD: return "WRONG_PASSWORD";
            case DEVUI_WIFI_SETUP_NO_ANSWER: return "NO_ANSWER";
            case DEVUI_WIFI_SETUP_NO_INTERNET: return "NO_INTERNET";
            case DEVUI_WIFI_SETUP_JOINED: return "JOINED";
            case DEVUI_WIFI_SETUP_CLOSED: return "CLOSED";
            case DEVUI_WIFI_SETUP_CONNECTED: return "CONNECTED";
            default: return "?";
            }
        }

        /// O callback do SDK: roda na task dele ou na do esp_timer. Só copia e volta.
        void aoConfigurar(const devui_wifi_setup_event_t *ev, void *)
        {
            Evento e = {};
            e.tipo = (uint8_t)ev->kind;
            e.phones = (int8_t)ev->phones;
            e.ms = millis();
            copiar(e.ssid, sizeof e.ssid, ev->ssid);
            copiar(e.ap, sizeof e.ap, ev->ap_ssid);
            copiar(e.senha, sizeof e.senha, ev->ap_pass);
            if (fila) xQueueSend(fila, &e, 0);

            taskENTER_CRITICAL(&trava);
            switch (ev->kind)
            {
            case DEVUI_WIFI_SETUP_OPEN:
                copia.aberta = true;
                copiar(copia.redeDaPlaca, sizeof(copia.redeDaPlaca), ev->ap_ssid);
                copiar(copia.senhaDaPlaca, sizeof(copia.senhaDaPlaca), ev->ap_pass);
                copiar(copia.qr, sizeof(copia.qr), ev->qr_text);
                // aberta de novo porque a nuvem não respondeu na rede escolhida: o aviso continua dizendo isso
                if (copia.passo != Passo::semInternet)
                {
                    copia.passo = Passo::esperando;
                    copia.redeEscolhida[0] = 0;
                }
                break;
            case DEVUI_WIFI_SETUP_PHONE:
                if (copia.passo == Passo::esperando || copia.passo == Passo::celular)
                    copia.passo = ev->phones > 0 ? Passo::celular : Passo::esperando;
                break;
            case DEVUI_WIFI_SETUP_TRYING:
                copia.passo = Passo::testando;
                copiar(copia.redeEscolhida, sizeof(copia.redeEscolhida), ev->ssid);
                break;
            case DEVUI_WIFI_SETUP_CONNECTED:
                copia.passo = Passo::nuvem;
                temRede = true; // o IP prova a senha: a rede escolhida é a guardada daqui em diante
                break;
            case DEVUI_WIFI_SETUP_WRONG_PASSWORD: copia.passo = Passo::senhaErrada; break;
            case DEVUI_WIFI_SETUP_NO_ANSWER: copia.passo = Passo::semResposta; break;
            case DEVUI_WIFI_SETUP_NO_INTERNET:
                copia.passo = Passo::semInternet;
                temRede = true; // a rede fica guardada, e a placa insiste nela
                break;
            case DEVUI_WIFI_SETUP_JOINED:
                copia.passo = Passo::pronta;
                temRede = true;
                break;
            case DEVUI_WIFI_SETUP_CLOSED:
                copia.aberta = false;
                copia.senhaDaPlaca[0] = 0;
                copia.qr[0] = 0;
                // fechada antes da nuvem (sem memória para as duas): o passo da rede escolhida continua
                if (copia.passo != Passo::nuvem && copia.passo != Passo::pronta && copia.passo != Passo::semInternet)
                    copia.passo = Passo::fechada;
                break;
            default: break;
            }
            taskEXIT_CRITICAL(&trava);
        }

        String redeDoDriver()
        {
            wifi_config_t c = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return "";
            char nome[33] = "";
            memcpy(nome, c.sta.ssid, 32);
            memset(&c, 0, sizeof(c));
            return String(nome);
        }

        void logarHeap(const char *quando)
        {
            // a RAM de 8 bits é a que o TLS usa; o ESP.getFreeHeap() soma uns 40 KB de IRAM que só aceitam 32 bits
            LOG("@heap livre8=%u maior8=%u min8=%u livre=%lu (%s)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), (unsigned long)ESP.getFreeHeap(), quando);
        }
    }

    const char *nomeDe(Passo p)
    {
        switch (p)
        {
        case Passo::esperando: return "esperando";
        case Passo::celular: return "celular";
        case Passo::testando: return "testando";
        case Passo::nuvem: return "nuvem";
        case Passo::senhaErrada: return "senha_errada";
        case Passo::semResposta: return "sem_resposta";
        case Passo::semInternet: return "sem_internet";
        case Passo::pronta: return "pronta";
        default: return "fechada";
        }
    }

    void iniciar()
    {
        fila = xQueueCreate(16, sizeof(Evento));
        // as linhas do próprio módulo (rede aberta, rede testada, o heap com o IP) e as do SDK em INFO
        esp_log_level_set("devui_wifi", ESP_LOG_INFO);
        logarHeap("antes do DevUIWifi");
        const esp_err_t r = DevUIWifi.begin(PRODUTO, PREFIXO_REDE, aoConfigurar);
        temRede = redeDoDriver().length() > 0;
        if (r != ESP_OK) LOG("wifi: DevUIWifi.begin recusou (%s)", esp_err_to_name(r));
        else if (temRede) LOG("wifi: conectando em \"%s\"", texto(redeDoDriver()));
        else LOG("wifi: sem rede guardada; a placa abre a rede dela para o celular");
    }

    void manter()
    {
        Evento e;
        while (fila && xQueueReceive(fila, &e, 0) == pdTRUE)
        {
            if (e.tipo == DEVUI_WIFI_SETUP_OPEN) LOG("@ap ssid=%s senha=%s", e.ap, e.senha);
            LOG("@wifi %s ssid=%s ap=%s phones=%d t=%lu", tipoDe(e.tipo), e.ssid, e.ap, e.phones, (unsigned long)e.ms);
            memset(&e, 0, sizeof e);
        }

        const bool agora = conectada();
        if (agora != estavaConectada)
        {
            estavaConectada = agora;
            if (agora) LOG("@sta ip=%s ssid=%s canal=%d", texto(ip()), texto(WiFi.SSID()), (int)WiFi.channel());
            else LOG("@sta caiu");
        }

        if (configuracao().aberta && millis() - heapLogadoEm >= HEAP_PERIODO_MS)
        {
            heapLogadoEm = millis();
            logarHeap("rede da placa no ar");
        }
    }

    void aoEventoDaNuvem(const void *evento) { DevUIWifi.onEvent((const devui_event_t *)evento); }

    void escolher(const String &ssid, const String &senha)
    {
        const esp_err_t r = DevUIWifi.join(texto(ssid), texto(senha));
        LOG("@cmd join %s", esp_err_to_name(r));
    }

    void abrir() { LOG("@cmd abrir %s", esp_err_to_name(DevUIWifi.open())); }
    void fechar() { LOG("@cmd fechar %s", esp_err_to_name(DevUIWifi.close())); }

    void esquecer()
    {
        const esp_err_t r = DevUIWifi.forget();
        if (r == ESP_OK) temRede = false;
        LOG("@cmd esquecer %s", esp_err_to_name(r));
    }

    Configuracao configuracao()
    {
        Copia c;
        taskENTER_CRITICAL(&trava);
        c = copia;
        taskEXIT_CRITICAL(&trava);
        Configuracao r;
        r.aberta = c.aberta;
        r.passo = c.passo;
        r.redeEscolhida = c.redeEscolhida;
        if (c.aberta)
        {
            r.redeDaPlaca = c.redeDaPlaca;
            r.senhaDaPlaca = c.senhaDaPlaca;
            r.qr = c.qr;
        }
        memset(&c, 0, sizeof(c));
        return r;
    }

    bool configurada() { return temRede; }
    bool conectada() { return WiFi.isConnected(); }
    String ssid() { return conectada() ? WiFi.SSID() : redeDoDriver(); }
    String ip() { return WiFi.localIP().toString(); }
}
