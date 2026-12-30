/* casa_pc.cpp in C: the same program, and what it says is the same. */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"

#include "casa_thing.h"

static bool formatting, button, over;

static uint16_t on_abrir(const CasaPortaoAbrirParams *p, const devui_thing_who_t *who)
{
    printf("abrir %u de=%u papel=%u quem=%s\n", p->tempo, who->from, who->role, who->who);
    if (p->tempo == 13) {
        return CASA_PORTAO_ABRIR_TRAVADO;
    }
    casa.portao.aberto = true;
    return 0;
}

static uint16_t on_ler(CasaLerReturns *reply, const devui_thing_who_t *who)
{
    (void)who;
    casa_text(reply->nota, sizeof reply->nota, "tudo certo");
    return 0;
}

static uint16_t on_formatar(CasaCartaoFormatarReturns *reply, const devui_thing_who_t *who)
{
    (void)reply, (void)who;
    printf("formatar\n");
    formatting = true;
    return DEVUI_THING_LATER;
}

static uint16_t on_rede(const CasaRedeParams *p, const devui_thing_who_t *who)
{
    (void)who;
    printf("rede %s\n", strcmp(p->senha, "uma senha comprida") == 0 ? "certa" : "errada");
    return 0;
}

static uint16_t on_set(const CasaState *novo, const devui_thing_who_t *who)
{
    (void)who;
    return novo->lampada.intensidade == 150 ? CASA_SET_TRAVADA : 0;
}

static void on_changed(const CasaState *s)
{
    printf("mudou %u %s\n", s->lampada.intensidade, s->nome);
    button = s->lampada.intensidade == 77;
    over = s->lampada.intensidade == 200;
}

int main(int argc, char **argv)
{
    static char roots[20000];
    const CasaPortaoAbrirParams seven = {7};
    const CasaCartaoFormatarReturns room = {1200};
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    struct devui_thing_options o = {.key = "pk_casa", .config = &cfg};
    FILE *f = argc == 4 ? fopen(argv[3], "rb") : NULL;
    int i;
    if (f == NULL) {
        return 2;
    }
    i = (int)fread(roots, 1, sizeof roots - 1, f);
    (void)fclose(f);
    if (i == 0) {
        return 2;
    }
    cfg.data_dir = argv[1];
    cfg.host = "localhost";
    cfg.port = (uint16_t)atoi(argv[2]);
    cfg.ca_pem = roots;
    setvbuf(stdout, NULL, _IONBF, 0);

    casa.on.portao_abrir = on_abrir;
    casa.on.ler = on_ler;
    casa.on.cartao_formatar = on_formatar;
    casa.on.rede = on_rede;
    casa.on.set = on_set;
    casa.on.changed = on_changed;
    casa.temperatura = 23.5f;
    casa_set_forno_falta(&casa, 300);
    if (casa_begin_with(&casa, &o) != 0) {
        printf("begin falhou\n");
        return 1;
    }
    while (!over) {
        if (button) {
            button = false;
            printf("botao %d\n", casa_ui_portao_abrir(&casa, &seven));
        }
        if (formatting && casa.lampada.intensidade == 90) {
            formatting = false;
            printf("formatado %d\n", casa_done_cartao_formatar(&casa, 0, &room));
        }
        casa_loop(&casa, 4000); /* it returns as soon as it served a request */
    }
    for (i = 0; i < 10; i++) { /* the last answer leaves */
        casa_loop(&casa, 50);
    }
    return devui_stop() == DEVUI_OK ? 0 : 1;
}
