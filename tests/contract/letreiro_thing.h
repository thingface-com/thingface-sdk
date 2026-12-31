/* letreiro, versão 1. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.
 *
 *   tela: 1 dos 1 campos, até 1 B de valores no estado completo
 *   action para o front: até 6 B (avisar)
 *   RAM no ESP8266: até 593 B (motor 448, variáveis 1, tela 4, esquema 140)
 *   flash: 144 B de tabelas, além do código do SDK
 */
#ifndef LETREIRO_H
#define LETREIRO_H

#ifdef DEVUI_THING_SCHEMA
#error "um programa tem um esquema só, e letreiro.h é o segundo: junte os dois num só"
#endif
#define DEVUI_THING_SCHEMA

#if defined(__has_include)
#if !__has_include(<devui/devui_thing.h>)
#error "o SDK do ThingFace instalado não conhece o esquema: atualize o SDK"
#endif
#endif
#include <assert.h>
#include <math.h>
#include <string.h>
#ifdef __cplusplus
#include <devui/devui_thing.hpp>
#else
#include <devui/devui_thing.h>
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L
#error "letreiro.h pede C11 ou mais novo: compile com -std=gnu11"
#endif
#endif
#if DEVUI_THING_ABI != 1 || DEVUI_SCHEMA_ABI != 1
#error "letreiro.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o devui do SDK instalado"
#endif

/* Uma cópia só no programa, por mais arquivos que incluam este. */
#ifndef DEVUI_THING_ONCE
#if defined(__cplusplus)
#define DEVUI_THING_ONCE inline
#define DEVUI_THING_MEMORY(type, name, n) inline type name[n]
#elif defined(_WIN32)
#define DEVUI_THING_ONCE __declspec(selectany)
#define DEVUI_THING_MEMORY(type, name, n) __declspec(selectany) type name[n] = {0}
#else
#define DEVUI_THING_ONCE __attribute__((weak))
#define DEVUI_THING_MEMORY(type, name, n) __attribute__((weak)) type name[n]
#endif
#endif
#ifndef DEVUI_THING_APART /* uma função que o compilador não junta a outra: o que ela tem na pilha é só dela */
#if defined(__GNUC__)
#define DEVUI_THING_APART __attribute__((noinline))
#else
#define DEVUI_THING_APART __declspec(noinline)
#endif
#endif
#ifndef DEVUI_CONTRACT_FLASH /* no ESP8266, uma constante ocupa RAM se não for posta na flash */
#if defined(ARDUINO_ARCH_ESP8266)
#include <pgmspace.h>
#define DEVUI_CONTRACT_FLASH PROGMEM
#else
#define DEVUI_CONTRACT_FLASH
#endif
#endif

#ifdef __cplusplus

struct LetreiroState {
    bool ligado = false;
};

namespace letreiro_generated {
extern const devui_thing_contract_t letreiro_contract;
struct Ui {
    static bool avisar() { return devui_thing_emit(&letreiro_contract, 0, nullptr); }
};
}

struct LetreiroThing : LetreiroState, tf::Thing<letreiro_generated::letreiro_contract> {
    static constexpr letreiro_generated::Ui ui{};
};
inline LetreiroThing thing;

namespace letreiro_generated {
inline uint16_t letreiro_call(devui_thing_call_t *c)
{
    (void)c;
    return DEVUI_THING_NONE;
}

#else /* C */

typedef struct {
    bool ligado;
} LetreiroState;
typedef struct {
    union {
        LetreiroState state; /* todas as variáveis, para copiar */
        struct {
            bool ligado;
        };
    };
} letreiro_thing_t;
DEVUI_THING_ONCE letreiro_thing_t letreiro = {0};

static uint16_t letreiro_call(devui_thing_call_t *c)
{
    (void)c;
    return DEVUI_THING_NONE;
}

#endif

#ifdef __cplusplus
inline constexpr LetreiroState *letreiro_object = &thing;
#else
#define letreiro_object &letreiro.state
#endif
DEVUI_THING_ONCE const devui_schema_value_t letreiro_values[1] DEVUI_CONTRACT_FLASH = {
    /* min, max, tolerance, offset, has, size, type, flags, decimals, set, from */
    {0u, 0u, 0u, offsetof(LetreiroState, ligado), 0u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT, 0u, 0u, 0u},
};
DEVUI_THING_ONCE const devui_schema_action_t letreiro_actions[1] DEVUI_CONTRACT_FLASH = {
    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */
    {0u, 0u, 0u, 0u, 0u, 0u, 2u, 0u, 0u, 0u}, /* 0: avisar */
};
DEVUI_THING_ONCE const devui_contract_field_t letreiro_fields[1] DEVUI_CONTRACT_FLASH = {
    /* os mesmos campos, para o motor da tela e do histórico: offset, tolerance, scale, max, type, flags */
    {(uint32_t)offsetof(LetreiroState, ligado), 0u, 1u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT},
};
DEVUI_THING_MEMORY(uint32_t, letreiro_work, 1);
DEVUI_THING_ONCE const devui_thing_def_t letreiro_def DEVUI_CONTRACT_FLASH = {
    {"letreiro", letreiro_values, NULL, NULL, letreiro_actions,
     {0x21, 0x20, 0x36, 0x23, 0x57, 0xc9, 0x75, 0x3f, 0xf6, 0x19, 0xe0, 0x3d, 0xf3, 0xce, 0x38, 0xca,
      0x8f, 0xa0, 0x63, 0x4c, 0x66, 0x6d, 0x0c, 0x36, 0x78, 0x18, 0xb2, 0x7e, 0xc2, 0x87, 0xff, 0xca},
     1u, 1u, 1u, 1u, 0u, false}, /* fields, actions, screen, set, history only */
    letreiro_call, letreiro_object, NULL, NULL, NULL,
    0u, sizeof(LetreiroState), false, false}; /* counts, reader */
DEVUI_THING_ONCE const devui_thing_contract_t letreiro_contract = {{
    "letreiro", letreiro_fields, 1u, 1u,
    {0x21, 0x20, 0x36, 0x23, 0x57, 0xc9, 0x75, 0x3f, 0xf6, 0x19, 0xe0, 0x3d, 0xf3, 0xce, 0x38, 0xca,
     0x8f, 0xa0, 0x63, 0x4c, 0x66, 0x6d, 0x0c, 0x36, 0x78, 0x18, 0xb2, 0x7e, 0xc2, 0x87, 0xff, 0xca},
    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */
    {2000u, 30000u, 60000u, 0u, 0u, 0u, 0u, 0u, 0u},
    (uint32_t)sizeof(LetreiroState), 0u,
    false, false, false, /* variable sample, history only, app */
    letreiro_work, (uint32_t)sizeof(letreiro_work),
    NULL, 0u
}, &letreiro_def};
#ifndef __cplusplus
#undef letreiro_object
#endif

#ifdef __cplusplus
} /* namespace letreiro_generated */
#else

/* A versão do firmware de quem não dá outra, nem tem a do projeto (o PROJECT_VER do ESP-IDF): a data em que o arquivo que
 * chama o begin foi compilado. */
static inline const char *letreiro_built(void)
{
    static char text[17];
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *const d = __DATE__, *const t = __TIME__;
    int m = 0;
    while (m < 11 && memcmp(months + 3 * m, d, 3) != 0) {
        m++;
    }
    memcpy(text, d + 7, 4);
    text[4] = text[7] = '-';
    text[5] = (char)('0' + (m + 1) / 10);
    text[6] = (char)('0' + (m + 1) % 10);
    text[8] = d[4] == ' ' ? '0' : d[4];
    text[9] = d[5];
    text[10] = ' ';
    memcpy(text + 11, t, 5);
    return text;
}
/* `o->config`: um devui_config_t inteiro, para quem não usa o padrão; `abi` e `built` não precisam ser preenchidos. 0, ou o
 * erro do SDK. */
static inline int letreiro_begin_with(letreiro_thing_t *c, const struct devui_thing_options *o)
{
    struct devui_thing_options x = *o;
    (void)c;
    x.abi = DEVUI_THING_ABI;
    x.built = letreiro_built();
    return devui_thing_begin(&letreiro_contract, &x);
}
/* `key`: a chave do produto (pk_...). */
static inline int letreiro_begin(letreiro_thing_t *c, const char *key)
{
    const struct devui_thing_options o = {.key = key};
    return letreiro_begin_with(c, &o);
}
/* Publica o que mudou e atende os pedidos; depois dorme até wait_ms, ou até chegar um pedido. */
static inline void letreiro_loop(letreiro_thing_t *c, uint32_t wait_ms)
{
    (void)c;
    devui_thing_wait(&letreiro_contract, wait_ms);
}
static inline bool letreiro_ui_avisar(letreiro_thing_t *c) { (void)c; return devui_thing_emit(&letreiro_contract, 0, NULL); }

#endif
#endif
