/* casa, versão 1. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.
 *
 *   tela: 6 dos 6 campos, até 21 B de valores no estado completo
 *   amostra: 2 B no pior caso, uma a cada 1 min
 *   pacote: nenhum, cada amostra vai na hora
 *   memória do histórico: 512 B, 224 amostras fora 4 cabeçalhos de trecho de 16 B: 3 h 44 min sem a nuvem
 *   margem: 444 B acima dos 68 B que as regras pedem
 *   pedido de mudança: 2 dos 6 campos, até 18 B
 *   pedido de action: até 27 B (rede)
 *   resposta de action: até 604 B (ler)
 *   action para o front: até 308 B (avisar)
 *   RAM no ESP8266: até 1.736 B (motor 448, histórico 512, fila dos pedidos 256, variáveis 64, funções 28, tela 48, esquema 136, actions 80, once 164)
 *   memória livre que uma função usa enquanto roda: até 620 B, por não caber na pilha
 *   flash: 544 B de tabelas, além do código do SDK
 */
#ifndef CASA_H
#define CASA_H

#ifdef DEVUI_THING_SCHEMA
#error "um programa tem um esquema só, e casa.h é o segundo: junte os dois num só"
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
#error "casa.h pede C11 ou mais novo: compile com -std=gnu11"
#endif
#endif
#if DEVUI_THING_ABI != 1 || DEVUI_SCHEMA_ABI != 1
#error "casa.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o devui do SDK instalado"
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

struct CasaState {
    float temperatura = NAN; /* °C; 1 casa; NAN: sem valor */
    struct {
        uint8_t intensidade = 0; /* até 200; o front muda */
    } lampada;
    struct {
        bool aberto = false;
    } portao;
    struct {
        tf::Countdown falta; /* segundos que faltam */
    } forno;
    tf::Countup ligada; /* segundos que passaram */
    tf::Text<10> nome; /* até 10 B; o front muda */
};
struct CasaAvisarParams {
    tf::Text<300> texto; /* até 300 B */
};
struct CasaPortaoAbrirParams {
    uint16_t tempo = 0; /* s; de 1 a 120 */
};
struct CasaLerReturns {
    tf::Text<600> nota; /* até 600 B */
};
struct CasaCartaoFormatarReturns {
    uint32_t livre = 0;
};
struct CasaRedeParams {
    tf::Text<20> senha; /* até 20 B */
};
struct CasaPortaoAbrir : CasaPortaoAbrirParams, tf::Who {
    typedef CasaPortaoAbrirParams Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, sem_energia = 1, travado = 2, later = DEVUI_THING_LATER };
};
struct CasaLer : tf::NoParams, tf::Who {
    typedef tf::NoParams Params;
    typedef CasaLerReturns Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
    Reply reply;
};
struct CasaCartaoFormatar : tf::NoParams, tf::Who {
    typedef tf::NoParams Params;
    typedef CasaCartaoFormatarReturns Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
    Reply reply;
};
struct CasaRede : CasaRedeParams, tf::Who {
    typedef CasaRedeParams Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
};
struct CasaSemFuncao : tf::NoParams, tf::Who {
    typedef tf::NoParams Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, later = DEVUI_THING_LATER };
};
typedef CasaPortaoAbrir PortaoAbrir;
typedef CasaCartaoFormatar CartaoFormatar;
struct CasaSet : CasaState, tf::Who { /* o estado como ficaria */
    typedef CasaState Params;
    typedef tf::NoReply Reply;
    enum Answer : uint16_t { ok = 0, trancada = 1, travada = 2, invalid = DEVUI_THING_INVALID | 255u };
};

namespace casa_generated {
extern const devui_thing_contract_t casa_contract;
struct On {
    struct {
        tf::On<CasaPortaoAbrir> abrir;
    } portao;
    tf::On<CasaLer> ler;
    struct {
        tf::On<CasaCartaoFormatar> formatar;
    } cartao;
    tf::On<CasaRede> rede;
    tf::On<CasaSemFuncao> sem_funcao;
    tf::On<CasaSet> set; /* opcional: confere uma mudança antes de ela valer */
    tf::Changed<CasaState> changed; /* opcional: o front mudou, e já vale */
};
struct Ui {
    static bool avisar(const CasaAvisarParams &p) { return devui_thing_emit(&casa_contract, 0, &p); }
    struct {
        static bool abrir(const CasaPortaoAbrirParams &p) { return devui_thing_emit(&casa_contract, 1, &p); }
    } portao;
};
struct Done {
    struct {
        struct {
            static bool ok() { return devui_thing_done(&casa_contract, 1, 0, nullptr); }
            static bool sem_energia() { return devui_thing_done(&casa_contract, 1, 1, nullptr); }
            static bool travado() { return devui_thing_done(&casa_contract, 1, 2, nullptr); }
        } abrir;
    } portao;
    struct {
        static bool ok(const CasaLerReturns &p) { return devui_thing_done(&casa_contract, 2, 0, &p); }
    } ler;
    struct {
        struct {
            static bool ok(const CasaCartaoFormatarReturns &p) { return devui_thing_done(&casa_contract, 3, 0, &p); }
        } formatar;
    } cartao;
    struct {
        static bool ok() { return devui_thing_done(&casa_contract, 4, 0, nullptr); }
    } rede;
    struct {
        static bool ok() { return devui_thing_done(&casa_contract, 5, 0, nullptr); }
    } sem_funcao;
};
}

struct CasaThing : CasaState, tf::Thing<casa_generated::casa_contract> {
    casa_generated::On on;
    static constexpr casa_generated::Ui ui{};
    static constexpr casa_generated::Done done{};
};
inline CasaThing thing;

namespace casa_generated {
inline uint16_t casa_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 1: return thing.on.portao.abrir.run(c);
    case 2: return thing.on.ler.run(c);
    case 3: return thing.on.cartao.formatar.run(c);
    case 4: return thing.on.rede.run(c);
    case 5: return thing.on.sem_funcao.run(c);
    case DEVUI_THING_SET: return thing.on.set.run(c);
    case DEVUI_THING_CHANGED: return thing.on.changed.run(thing);
    default: return DEVUI_THING_NONE;
    }
}

#else /* C */

typedef struct {
    float temperatura; /* °C; 1 casa; NAN: sem valor */
    struct {
        uint8_t intensidade; /* até 200; o front muda */
    } lampada;
    struct {
        bool aberto;
    } portao;
    struct {
        devui_countdown_t falta; /* segundos que faltam, em .left */
    } forno;
    devui_countup_t ligada; /* segundos que passaram, em .past */
    char nome[11]; /* até 10 B; o front muda */
} CasaState;
typedef struct {
    char texto[301]; /* até 300 B */
} CasaAvisarParams;
typedef struct {
    uint16_t tempo; /* s; de 1 a 120 */
} CasaPortaoAbrirParams;
typedef struct {
    char nota[601]; /* até 600 B */
} CasaLerReturns;
typedef struct {
    uint32_t livre;
} CasaCartaoFormatarReturns;
typedef struct {
    char senha[21]; /* até 20 B */
} CasaRedeParams;
enum { CASA_PORTAO_ABRIR_SEM_ENERGIA = 1, CASA_PORTAO_ABRIR_TRAVADO = 2 }; /* portao.abrir: 0 é ok, e DEVUI_THING_LATER, depois */
enum { CASA_SET_TRANCADA = 1, CASA_SET_TRAVADA = 2 }; /* on.set: 0 é ok */
typedef struct {
    union {
        CasaState state; /* todas as variáveis, para copiar */
        struct {
            float temperatura; /* °C; 1 casa; NAN: sem valor */
            struct {
                uint8_t intensidade; /* até 200; o front muda */
            } lampada;
            struct {
                bool aberto;
            } portao;
            struct {
                devui_countdown_t falta; /* segundos que faltam, em .left */
            } forno;
            devui_countup_t ligada; /* segundos que passaram, em .past */
            char nome[11]; /* até 10 B; o front muda */
        };
    };
    struct {
        uint16_t (*portao_abrir)(const CasaPortaoAbrirParams *p, const devui_thing_who_t *who);
        uint16_t (*ler)(CasaLerReturns *reply, const devui_thing_who_t *who);
        uint16_t (*cartao_formatar)(CasaCartaoFormatarReturns *reply, const devui_thing_who_t *who);
        uint16_t (*rede)(const CasaRedeParams *p, const devui_thing_who_t *who);
        uint16_t (*sem_funcao)(const devui_thing_who_t *who);
        uint16_t (*set)(const CasaState *novo, const devui_thing_who_t *who); /* opcional: confere uma mudança antes de ela valer */
        void (*changed)(const CasaState *s); /* opcional: o front mudou, e já vale */
    } on;
} casa_thing_t;
DEVUI_THING_ONCE casa_thing_t casa = {.state = {.temperatura = NAN}};

/* Um parâmetro pode ser uma senha: nada do pedido fica na pilha. */
static void casa_wipe(void *p, size_t n)
{
    volatile uint8_t *b = (volatile uint8_t *)p; /* um memset no fim da função o compilador tira */
    while (n-- != 0) {
        *b++ = 0;
    }
}
static DEVUI_THING_APART uint16_t casa_run_portao_abrir(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    CasaPortaoAbrirParams p;
    if (!devui_thing_read(c, &p)) {
        casa_wipe(&p, sizeof p);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = casa.on.portao_abrir(&p, &who);
    casa_wipe(&p, sizeof p);
    return answer;
}
static DEVUI_THING_APART uint16_t casa_run_ler(devui_thing_call_t *c)
{
    struct {
        CasaLerReturns reply;
    } *const m = devui_thing_borrow(sizeof *m); /* grande demais para a pilha */
    devui_thing_who_t who;
    uint16_t answer;
    if (m == NULL) {
        return DEVUI_THING_BUSY;
    }
    devui_thing_asker(c, &who);
    answer = casa.on.ler(&m->reply, &who);
    if (answer == 0 && !devui_thing_returns(c, &m->reply)) {
        answer = DEVUI_THING_LOST;
    }
    devui_thing_give_back(m, sizeof *m);
    return answer;
}
static DEVUI_THING_APART uint16_t casa_run_cartao_formatar(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    CasaCartaoFormatarReturns reply = {0};
    devui_thing_asker(c, &who);
    answer = casa.on.cartao_formatar(&reply, &who);
    if (answer == 0 && !devui_thing_returns(c, &reply)) {
        answer = DEVUI_THING_LOST;
    }
    casa_wipe(&reply, sizeof reply);
    return answer;
}
static DEVUI_THING_APART uint16_t casa_run_rede(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    CasaRedeParams p;
    if (!devui_thing_read(c, &p)) {
        casa_wipe(&p, sizeof p);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = casa.on.rede(&p, &who);
    casa_wipe(&p, sizeof p);
    return answer;
}
static DEVUI_THING_APART uint16_t casa_run_sem_funcao(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    devui_thing_asker(c, &who);
    answer = casa.on.sem_funcao(&who);
    return answer;
}
static DEVUI_THING_APART uint16_t casa_run_set(devui_thing_call_t *c)
{
    devui_thing_who_t who;
    uint16_t answer;
    CasaState novo;
    if (!devui_thing_read(c, &novo)) {
        casa_wipe(&novo, sizeof novo);
        return DEVUI_THING_LOST;
    }
    devui_thing_asker(c, &who);
    answer = casa.on.set(&novo, &who);
    casa_wipe(&novo, sizeof novo);
    return answer;
}
static uint16_t casa_call(devui_thing_call_t *c)
{
    switch (c->action) {
    case 1:
        return casa.on.portao_abrir == NULL ? DEVUI_THING_NONE : casa_run_portao_abrir(c);
    case 2:
        return casa.on.ler == NULL ? DEVUI_THING_NONE : casa_run_ler(c);
    case 3:
        return casa.on.cartao_formatar == NULL ? DEVUI_THING_NONE : casa_run_cartao_formatar(c);
    case 4:
        return casa.on.rede == NULL ? DEVUI_THING_NONE : casa_run_rede(c);
    case 5:
        return casa.on.sem_funcao == NULL ? DEVUI_THING_NONE : casa_run_sem_funcao(c);
    case DEVUI_THING_SET:
        return casa.on.set == NULL ? DEVUI_THING_NONE : casa_run_set(c);
    case DEVUI_THING_CHANGED:
        if (casa.on.changed == NULL) {
            return DEVUI_THING_NONE;
        }
        casa.on.changed(&casa.state);
        return 0;
    default:
        return DEVUI_THING_NONE;
    }
}

#endif

#ifdef __cplusplus
inline constexpr CasaState *casa_object = &thing;
#else
#define casa_object &casa.state
#endif
DEVUI_THING_ONCE const devui_schema_value_t casa_values[11] DEVUI_CONTRACT_FLASH = {
    /* min, max, tolerance, offset, has, size, type, flags, decimals, set, from */
    {0xFFFF8001u, 32767u, 0u, offsetof(CasaState, temperatura), 0u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_HISTORY, 1u, 0u, 0u},
    {0u, 200u, 0u, offsetof(CasaState, lampada.intensidade), 0u, 0u, DEVUI_CT_UINT8, DEVUI_CF_SCREEN, 0u, 2u, 3u},
    {0u, 0u, 0u, offsetof(CasaState, portao.aberto), 0u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT, 0u, 0u, 0u},
    {0u, 0u, 0u, offsetof(CasaState, forno.falta), 0u, 0u, DEVUI_CT_COUNTDOWN, DEVUI_CF_SCREEN, 0u, 0u, 0u},
    {0u, 0u, 0u, offsetof(CasaState, ligada), 0u, 0u, DEVUI_CT_COUNTUP, DEVUI_CF_SCREEN, 0u, 0u, 0u},
    {0u, 0u, 0u, offsetof(CasaState, nome), 0u, 10u, DEVUI_CT_TEXT, DEVUI_CF_SCREEN, 0u, 1u, 1u},
    {0u, 0u, 0u, offsetof(CasaAvisarParams, texto), 0u, 300u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u}, /* 6: avisar, parâmetros */
    {1u, 120u, 0u, offsetof(CasaPortaoAbrirParams, tempo), 0u, 0u, DEVUI_CT_UINT16, 0u, 0u, 0u, 0u}, /* 7: portao.abrir, parâmetros */
    {0u, 0u, 0u, offsetof(CasaLerReturns, nota), 0u, 600u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u}, /* 8: ler, retornos */
    {0u, 4294967295u, 0u, offsetof(CasaCartaoFormatarReturns, livre), 0u, 0u, DEVUI_CT_UINT32, 0u, 0u, 0u, 0u}, /* 9: cartao.formatar, retornos */
    {0u, 0u, 0u, offsetof(CasaRedeParams, senha), 0u, 20u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u}, /* 10: rede, parâmetros */
};
DEVUI_THING_ONCE const devui_schema_action_t casa_actions[6] DEVUI_CONTRACT_FLASH = {
    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */
    {0u, 6u, 0u, sizeof(CasaAvisarParams), 1u, 0u, 2u, 0u, 0u, 0u}, /* 0: avisar */
    {10000u, 7u, 0u, sizeof(CasaPortaoAbrirParams), 1u, 0u, 3u, 2u, 3u, 0u}, /* 1: portao.abrir */
    {10000u, 0u, 8u, 0u, 0u, 1u, 1u, 3u, 3u, DEVUI_SCHEMA_READS}, /* 2: ler */
    {600000u, 0u, 9u, 0u, 0u, 1u, 1u, 1u, 3u, DEVUI_SCHEMA_ONCE}, /* 3: cartao.formatar */
    {2000u, 10u, 0u, sizeof(CasaRedeParams), 1u, 0u, 1u, 2u, 1u, 0u}, /* 4: rede */
    {10000u, 0u, 0u, 0u, 0u, 0u, 1u, 2u, 3u, 0u}, /* 5: sem_funcao */
};
DEVUI_THING_ONCE const devui_contract_field_t casa_fields[6] DEVUI_CONTRACT_FLASH = {
    /* os mesmos campos, para o motor da tela e do histórico: offset, tolerance, scale, max, type, flags */
    {(uint32_t)offsetof(CasaState, temperatura), 0u, 10u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_HISTORY | DEVUI_CF_NULL},
    {(uint32_t)offsetof(CasaState, lampada.intensidade), 0u, 1u, 0u, DEVUI_CT_UINT8, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(CasaState, portao.aberto), 0u, 1u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT},
    {(uint32_t)offsetof(CasaState, forno.falta), 0u, 1u, 0u, DEVUI_CT_COUNTDOWN, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(CasaState, ligada), 0u, 1u, 0u, DEVUI_CT_COUNTUP, DEVUI_CF_SCREEN},
    {(uint32_t)offsetof(CasaState, nome), 0u, 1u, 10u, DEVUI_CT_TEXT, DEVUI_CF_SCREEN},
};
DEVUI_THING_MEMORY(uint32_t, casa_work, 12);
DEVUI_THING_MEMORY(uint32_t, casa_history, 128);
DEVUI_THING_MEMORY(uint32_t, casa_queue, 64);
DEVUI_THING_MEMORY(devui_thing_later_t, casa_later, 5);
DEVUI_THING_MEMORY(devui_schema_once_t, casa_once, 1);
DEVUI_THING_ONCE const devui_thing_def_t casa_def DEVUI_CONTRACT_FLASH = {
    {"casa", casa_values, NULL, NULL, casa_actions,
     {0xc9, 0x6c, 0xa8, 0x67, 0x72, 0x7a, 0x52, 0x53, 0xe5, 0x46, 0x11, 0xf9, 0x1b, 0x69, 0x6c, 0x9e,
      0x73, 0x82, 0x3e, 0xc9, 0x1c, 0xf6, 0x23, 0xa1, 0x0c, 0x9f, 0xed, 0x95, 0x26, 0xaf, 0x35, 0x04},
     1u, 6u, 6u, 6u, 2u, false}, /* fields, actions, screen, set, history only */
    casa_call, casa_object, (uint8_t *)casa_queue, casa_later, casa_once,
    256u, sizeof(CasaState), true, true}; /* counts, reader */
DEVUI_THING_ONCE const devui_thing_contract_t casa_contract = {{
    "casa", casa_fields, 6u, 1u,
    {0xc9, 0x6c, 0xa8, 0x67, 0x72, 0x7a, 0x52, 0x53, 0xe5, 0x46, 0x11, 0xf9, 0x1b, 0x69, 0x6c, 0x9e,
     0x73, 0x82, 0x3e, 0xc9, 0x1c, 0xf6, 0x23, 0xa1, 0x0c, 0x9f, 0xed, 0x95, 0x26, 0xaf, 0x35, 0x04},
    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */
    {2000u, 30000u, 60000u, 0u, 60000u, 0u, 0u, 0u, 1u},
    (uint32_t)sizeof(CasaState), 2u,
    false, false, false, /* variable sample, history only, app */
    casa_work, (uint32_t)sizeof(casa_work),
    casa_history, 512u
}, &casa_def};
#ifndef __cplusplus
#undef casa_object
#endif

#ifdef __cplusplus
} /* namespace casa_generated */
#else

/* A versão do firmware de quem não dá outra, nem tem a do projeto (o PROJECT_VER do ESP-IDF): a data em que o arquivo que
 * chama o begin foi compilado. */
static inline const char *casa_built(void)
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
static inline int casa_begin_with(casa_thing_t *c, const struct devui_thing_options *o)
{
    struct devui_thing_options x = *o;
    (void)c;
    x.abi = DEVUI_THING_ABI;
    x.built = casa_built();
    return devui_thing_begin(&casa_contract, &x);
}
/* `key`: a chave do produto (pk_...). */
static inline int casa_begin(casa_thing_t *c, const char *key)
{
    const struct devui_thing_options o = {.key = key};
    return casa_begin_with(c, &o);
}
/* Publica o que mudou e atende os pedidos; depois dorme até wait_ms, ou até chegar um pedido. */
static inline void casa_loop(casa_thing_t *c, uint32_t wait_ms)
{
    (void)c;
    devui_thing_wait(&casa_contract, wait_ms);
}
/* Um texto numa variável, num parâmetro ou num retorno: casa_text(p.nome, sizeof p.nome, "..."). O maior é cortado onde
 * começa um caractere. */
static inline void casa_text(char *to, size_t size, const char *from)
{
    size_t n = 0;
    from = from != NULL ? from : "";
    for (; n + 1 < size && *from != 0; n++) {
        to[n] = *from++;
    }
    if (((uint8_t)*from & 0xC0u) == 0x80u) {
        while (n != 0 && ((uint8_t)to[--n] & 0xC0u) == 0x80u) {
        }
    }
    memset(to + n, 0, size - n);
}
static inline void casa_set_forno_falta(casa_thing_t *c, uint32_t seconds) /* 0 para */
{
    c->forno.falta.left = (uint16_t)(seconds < 0xFFFFu ? seconds : 0xFFFFu);
    c->forno.falta.end = seconds != 0 ? devui_thing_now_s() + c->forno.falta.left : 0;
}
static inline void casa_set_ligada(casa_thing_t *c, uint32_t seconds) /* 0: começa agora */
{
    c->ligada.past = seconds;
    c->ligada.since = devui_thing_now_s() - seconds;
}
static inline void casa_set_nome(casa_thing_t *c, const char *text) { casa_text(c->nome, sizeof c->nome, text); }
static inline bool casa_ui_avisar(casa_thing_t *c, const CasaAvisarParams *p) { (void)c; return devui_thing_emit(&casa_contract, 0, p); }
static inline bool casa_ui_portao_abrir(casa_thing_t *c, const CasaPortaoAbrirParams *p) { (void)c; return devui_thing_emit(&casa_contract, 1, p); }
static inline bool casa_done_portao_abrir(casa_thing_t *c, uint16_t answer) { (void)c; return devui_thing_done(&casa_contract, 1, answer, NULL); }
static inline bool casa_done_ler(casa_thing_t *c, uint16_t answer, const CasaLerReturns *reply) { (void)c; return devui_thing_done(&casa_contract, 2, answer, reply); }
static inline bool casa_done_cartao_formatar(casa_thing_t *c, uint16_t answer, const CasaCartaoFormatarReturns *reply) { (void)c; return devui_thing_done(&casa_contract, 3, answer, reply); }
static inline bool casa_done_rede(casa_thing_t *c, uint16_t answer) { (void)c; return devui_thing_done(&casa_contract, 4, answer, NULL); }
static inline bool casa_done_sem_funcao(casa_thing_t *c, uint16_t answer) { (void)c; return devui_thing_done(&casa_contract, 5, answer, NULL); }

#endif

#ifdef DEVUI_CONN_TXQ
#define CASA_TXQ DEVUI_CONN_TXQ
#else
#define CASA_TXQ 4096u /* o padrão de devui_conn.h */
#endif
static_assert(614u <= CASA_TXQ, "casa: a resposta de ler chega a 604 B e não cabe na fila de envio deste chip, DEVUI_CONN_TXQ; o que mais pesa é nota, com 602 B");
static_assert(318u <= CASA_TXQ, "casa: a action avisar para o front chega a 308 B e não cabe na fila de envio deste chip, DEVUI_CONN_TXQ; o que mais pesa é texto, com 302 B");
#undef CASA_TXQ

#endif
