/* Two more schemas in the same program, which only a test of the engine has: `botao`, of one action and no field, and `letreiro`,
 * to which nothing comes. A file of their own, for the generated header lets no program include two. In C its objects are weak
 * symbols, which the others name with an `extern`. */
#include "botao_thing.h"
#undef DEVUI_THING_SCHEMA
#include "letreiro_thing.h"

static uint16_t on_tocar(const devui_thing_who_t *who)
{
    (void)who;
    return 0;
}

void botao_ready(void);
void botao_ready(void)
{
    botao.on.tocar = on_tocar;
}
