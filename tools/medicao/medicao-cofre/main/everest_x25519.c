/* The Everest/HACL* Curve25519 that ships inside the IDF's mbedTLS (3rdparty/everest). The IDF builds the library
 * without MBEDTLS_ECDH_VARIANT_EVEREST_ENABLED, so its sources compile to nothing; this unit compiles the same file
 * with the variant on, only to time the scalar multiplication beside mbedTLS's default ECP path. On a 32-bit MCU there
 * is no __int128, so mbedTLS picks its "legacy" 64-bit-limb code with the emulated 128-bit multiply. */
#define MBEDTLS_ECDH_VARIANT_EVEREST_ENABLED
#include "Hacl_Curve25519_joined.c"
