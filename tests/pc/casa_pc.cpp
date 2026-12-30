/* A program of the SDK on a computer with a schema, as a person writes one: the generated casa_thing.h in C++ (casa_pc.c is the
 * same in C), a loop, and nothing of a test inside. The page that tests/test_pc_sdk.py plays asks for everything it does.
 *
 *     casa_pc_cpp <data folder> <port of the gateway> <its roots, PEM> */
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "devui.h"

#include "casa_thing.h"

static bool formatting, button, over;

int main(int argc, char **argv)
{
    if (argc != 4) {
        return 2;
    }
    std::ifstream file(argv[3], std::ios::binary);
    const std::string roots{std::istreambuf_iterator<char>(file), {}};
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.data_dir = argv[1];
    cfg.host = "localhost";
    cfg.port = static_cast<uint16_t>(std::atoi(argv[2]));
    cfg.ca_pem = roots.c_str();
    cfg.project_key = "pk_casa";
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    thing.on.portao.abrir = [](auto &p) {
        std::printf("abrir %u de=%u papel=%u quem=%s\n", p.tempo, p.from, p.role, p.who);
        if (p.tempo == 13) {
            return p.travado;
        }
        thing.portao.aberto = true;
        return p.ok;
    };
    thing.on.ler = [](auto &p) { p.reply.nota = "tudo certo"; };
    thing.on.cartao.formatar = [](auto &p) {
        std::printf("formatar\n");
        formatting = true;
        return p.later;
    };
    thing.on.rede = [](auto &p) { std::printf("rede %s\n", p.senha == "uma senha comprida" ? "certa" : "errada"); };
    thing.on.set = [](auto &novo) { return novo.lampada.intensidade == 150 ? novo.travada : novo.ok; };
    thing.on.changed = [](auto &s) {
        std::printf("mudou %u %s\n", s.lampada.intensidade, s.nome.c_str());
        button = s.lampada.intensidade == 77;
        over = s.lampada.intensidade == 200;
    };
    thing.temperatura = 23.5f;
    thing.forno.falta = 300;
    if (!thing.begin(cfg)) {
        std::printf("begin falhou\n");
        return 1;
    }
    while (!over) {
        if (button) {
            button = false;
            std::printf("botao %d\n", thing.ui.portao.abrir({7}));
        }
        if (formatting && thing.lampada.intensidade == 90) {
            formatting = false;
            std::printf("formatado %d\n", thing.done.cartao.formatar.ok({1200}));
        }
        thing.loop(4000); /* it returns as soon as it served a request */
    }
    for (int i = 0; i < 10; i++) { /* the last answer leaves */
        thing.loop(50);
    }
    return devui_stop() == DEVUI_OK ? 0 : 1;
}
