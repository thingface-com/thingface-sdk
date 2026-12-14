/* Os verificadores Ed25519 da T37.4 atrás de verificador_t (candidatos.h). */
#include "candidatos.h"

#include <string.h>

#if MED_MONO
#include "monocypher-ed25519.h"
static int v_mono(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg, size_t len)
{
    /* Monocypher 4.0.2: 0 = válida; recusa S >= L e pontos fora da curva */
    return crypto_ed25519_check(sig, pk, msg, len) == 0;
}
#endif

#if MED_ORLP
#undef ED25519_H /* o monocypher-ed25519.h usa o mesmo guarda do ed25519.h do orlp */
#include "ed25519.h"
static int v_orlp(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg, size_t len)
{
    /* orlp/ed25519 (ref10 do SUPERCOP): 1 = válida; só confere os 3 bits altos de S */
    return ed25519_verify(sig, msg, len, pk);
}
#endif

#if MED_TWEET
#include "tweetnacl.h"
static int v_tweet(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg, size_t len)
{
    /* TweetNaCl: crypto_sign_open(m, &mlen, sm, n, pk) com sm = sig || msg; m precisa de n bytes. Os dois buffers
     * fazem parte do custo de pilha desse candidato. */
    unsigned char sm[64 + MED_MSG_MAX], m[64 + MED_MSG_MAX];
    unsigned long long mlen = 0;
    if (len > MED_MSG_MAX) {
        return 0;
    }
    memcpy(sm, sig, 64);
    memcpy(sm + 64, msg, len);
    return crypto_sign_open(m, &mlen, sm, 64 + len, pk) == 0;
}

/* o TweetNaCl referencia randombytes (só a geração de chaves); a verificação nunca chama */
void randombytes(unsigned char *x, unsigned long long n);
void randombytes(unsigned char *x, unsigned long long n)
{
    memset(x, 0, (size_t)n);
}
#endif

static int v_nada(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg, size_t len)
{
    (void)sig, (void)pk, (void)msg, (void)len;
    return 0;
}

const candidato_t CANDIDATOS[] = {
#if MED_MONO
    {"monocypher", v_mono},
#endif
#if MED_ORLP
    {"orlp", v_orlp},
#endif
#if MED_TWEET
    {"tweetnacl", v_tweet},
#endif
    {"base", v_nada}, /* a pilha e o tempo de chamar uma função vazia: a base que se subtrai */
};
const size_t N_CANDIDATOS = sizeof CANDIDATOS / sizeof CANDIDATOS[0];
