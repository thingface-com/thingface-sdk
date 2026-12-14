/* Os verificadores Ed25519 comparados na T37.4 (testes do OTA), atrás de uma assinatura só. Cada um entra no build
 * com MED_MONO, MED_ORLP e MED_TWEET (1 = ligado); com nenhum ligado o firmware é a base da medição de tamanho. Os
 * fontes vêm de fontes.py (third_party/, fora do git). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MED_MONO
#define MED_MONO 1
#endif
#ifndef MED_ORLP
#define MED_ORLP 1
#endif
#ifndef MED_TWEET
#define MED_TWEET 1
#endif

/* 1 = assinatura válida; 0 = recusada */
typedef int (*verificador_t)(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg, size_t len);

typedef struct {
    const char *nome;
    verificador_t verificar;
} candidato_t;

extern const candidato_t CANDIDATOS[];
extern const size_t N_CANDIDATOS;

/* a maior mensagem que o TweetNaCl aceita aqui (o crypto_sign_open pede sig || msg num buffer só) */
#define MED_MSG_MAX 128u

#ifdef __cplusplus
}
#endif
