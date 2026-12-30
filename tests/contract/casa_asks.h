/* The program of the tests of the engine: casa_thing.h, which `devui schema gen` wrote of casa_thing.json (test_devui_thing.py
 * checks that it is the same one), with one of each kind of what the engine tells apart; and the requests that a page makes
 * of it. In C, `casa` and casa_contract; in C++, `thing` and casa_generated::casa_contract. */
#ifndef CASA_ASKS_H
#define CASA_ASKS_H

#include "casa_thing.h"
#include "../thing_cloud.h"

#ifdef __cplusplus
#define CASA_CONTRACT casa_generated::casa_contract
#else
#define CASA_CONTRACT casa_contract
#endif

/* the numbers of the actions */
enum {
    CASA_AVISAR = 0,      /* only to the front, so that the ones after it have another place among the board's */
    CASA_PORTAO_ABRIR,    /* both ways; operator; refuse: sem_energia, travado */
    CASA_LER,             /* a reader's; reads */
    CASA_CARTAO_FORMATAR, /* the owner's; once; 10 min */
    CASA_REDE,            /* only people; 2 s */
    CASA_SEM_FUNCAO,      /* the program never has a function for it */
    CASA_ACTIONS
};

/* ---- the requests of a page, by hand ---------------------------------------------------------------------------------- */

typedef struct {
    uint8_t b[64];
    size_t n;
} msg_t;

static inline msg_t begin(uint8_t kind)
{
    msg_t m;
    memset(&m, 0, sizeof m);
    m.b[0] = kind;
    memcpy(m.b + 1, CASA_CONTRACT.contract.hash, 4);
    m.n = 5;
    return m;
}

static inline msg_t set_lampada(uint8_t v)
{
    msg_t m = begin(DEVUI_SCHEMA_M_SET);
    m.b[m.n++] = 0x01; /* of the two with `set`, the first */
    m.b[m.n++] = v;
    return m;
}

static inline msg_t action(uint8_t number)
{
    msg_t m = begin(DEVUI_SCHEMA_M_ACTION);
    m.b[m.n++] = number;
    return m;
}

static inline msg_t abrir(uint16_t tempo)
{
    msg_t m = action(CASA_PORTAO_ABRIR);
    devui_put_u16(m.b + m.n, tempo);
    m.n += 2;
    return m;
}

static inline msg_t formatar(uint8_t id, uint32_t boot)
{
    msg_t m = action(CASA_CARTAO_FORMATAR);
    memset(m.b + m.n, id, DEVUI_SCHEMA_ID);
    devui_put_u32(m.b + m.n + DEVUI_SCHEMA_ID, boot);
    m.n += DEVUI_SCHEMA_ID + 4u;
    return m;
}

static inline msg_t rede(const char *senha)
{
    msg_t m = action(CASA_REDE);
    m.b[m.n++] = (uint8_t)strlen(senha);
    memcpy(m.b + m.n, senha, strlen(senha));
    m.n += strlen(senha);
    return m;
}

#endif
