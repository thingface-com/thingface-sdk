#include "nuvem.h"

#include <DevUI.h>
#include <Preferences.h>

#include <atomic>

#include "config.h"
#include "rede.h"

#ifdef PAGINA_EMBUTIDA
#include "devui_bundle.h"
#endif

namespace nuvem
{
    namespace
    {
        constexpr size_t TAM_LINK = 80;

        struct Evento
        {
            uint8_t tipo;
            char codigo[12];
            char link[TAM_LINK];
        };

        QueueHandle_t eventos = nullptr;
        bool ativo = false;
        std::atomic<bool> conectada{false};
        bool conectadaVista = false;
        char codigo[12] = "";
        char link[TAM_LINK] = "";
        Preferences nvs;

        constexpr uint8_t DONO_DESCONHECIDO = 0;
        constexpr uint8_t DONO_NAO = 1;
        constexpr uint8_t DONO_SIM = 2;
        uint8_t dono = DONO_DESCONHECIDO;

        void definirDono(uint8_t v)
        {
            if (v == dono) return;
            dono = v;
            nvs.putUChar("dono", v);
            LOG("@dono %s", v == DONO_SIM ? "sim" : v == DONO_NAO ? "nao" : "desconhecido");
        }

        void aoEvento(const devui_event_t *ev, void *)
        {
            // a página do celular precisa da resposta da nuvem e do link de pareamento
            rede::aoEventoDaNuvem(ev);
            switch (ev->type)
            {
            case DEVUI_EV_ONLINE: conectada = true; break;
            case DEVUI_EV_OFFLINE: conectada = false; break;
            case DEVUI_EV_PAIR_CODE:
            case DEVUI_EV_PAIRED:
            case DEVUI_EV_UNPAIRED:
            case DEVUI_EV_OWNER_CHANGED:
                break;
            default:
                return;
            }
            static Evento e;
            memset(&e, 0, sizeof(e));
            e.tipo = (uint8_t)ev->type;
            if (ev->type == DEVUI_EV_PAIR_CODE && ev->pair_code && strlen(ev->pair_code) == 8)
            {
                snprintf(e.codigo, sizeof(e.codigo), "%.4s-%.4s", ev->pair_code, ev->pair_code + 4);
                if (ev->pair_url && strlen(ev->pair_url) < sizeof(e.link)) strlcpy(e.link, ev->pair_url, sizeof(e.link));
            }
            (void)xQueueSend(eventos, &e, 0);
        }

        void aoReceber(const devui_msg_t *m, void *)
        {
            // a página só mostra o que a placa diz; um pedido recebe o estado
            if (m->flags & DEVUI_REQUEST)
            {
                static const char ok[] = "{\"ok\":true}";
                DevUI.reply(m, ok, sizeof(ok) - 1);
            }
        }
    }

    void iniciar()
    {
        eventos = xQueueCreate(8, sizeof(Evento));
        nvs.begin("nuvem", false);
        dono = nvs.getUChar("dono", DONO_DESCONHECIDO);
        DevUI.onMessage(aoReceber);
        DevUI.onEvent(aoEvento);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
        devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
#pragma GCC diagnostic pop
        cfg.fw_version = VERSAO_FIRMWARE;
#ifdef NUVEM_PROJECT_KEY
        cfg.project_key = NUVEM_PROJECT_KEY;
#endif
#ifdef PAGINA_EMBUTIDA
        cfg.bundle = DEVUI_BUNDLE.bundle;
        cfg.bundle_size = DEVUI_BUNDLE.bundle_size;
        cfg.manifest = DEVUI_BUNDLE.manifest;
        cfg.manifest_size = DEVUI_BUNDLE.manifest_size;
#endif
        const devui_err_t r = DevUI.begin(cfg);
        ativo = r == ESP_OK;
        LOG("nuvem: DevUI.begin: %s (erro %d), device_id %s", ativo ? "ok" : "recusado", (int)r, deviceId());
    }

    void atender()
    {
        if (!ativo) return;
        const bool agora = conectada;
        if (agora != conectadaVista)
        {
            conectadaVista = agora;
            LOG("@nuvem %s", agora ? "online" : "offline");
        }
        Evento e;
        while (xQueueReceive(eventos, &e, 0) == pdTRUE)
        {
            switch (e.tipo)
            {
            case DEVUI_EV_PAIR_CODE:
                definirDono(DONO_NAO);
                if (e.codigo[0] && strcmp(codigo, e.codigo) != 0)
                {
                    strlcpy(codigo, e.codigo, sizeof(codigo));
                    strlcpy(link, e.link, sizeof(link));
                    LOG("@par codigo=%s link=%s", codigo, link[0] ? link : "-");
                }
                break;
            case DEVUI_EV_PAIRED:
            case DEVUI_EV_OWNER_CHANGED:
                codigo[0] = 0;
                link[0] = 0;
                LOG("@par pareada");
                definirDono(DONO_SIM);
                break;
            case DEVUI_EV_UNPAIRED:
                LOG("@par despareada");
                definirDono(DONO_NAO);
                break;
            default:
                break;
            }
        }
    }

    bool resetDeFabrica()
    {
        const devui_err_t r = DevUI.factoryReset();
        LOG("@cmd reset %s (erro %d)", r == ESP_OK ? "feito" : "falhou", (int)r);
        if (r == ESP_OK)
        {
            codigo[0] = 0;
            definirDono(DONO_NAO);
        }
        return r == ESP_OK;
    }

    bool online() { return conectada; }
    bool semDono() { return dono == DONO_NAO; }
    void marcarSemDono()
    {
        if (dono == DONO_DESCONHECIDO) definirDono(DONO_NAO);
    }
    const char *codigoDePareamento() { return codigo; }
    const char *linkDePareamento() { return link; }
    const char *deviceId()
    {
        const char *id = DevUI.deviceId();
        return id ? id : "-";
    }
}
