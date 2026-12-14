#ifndef DEVUI_BUNDLE_H
#define DEVUI_BUNDLE_H

/* The arrays devui_add_bundle(<target> <web dir>) generates (tools/devui_pack.py --c-source): the DVU1 container and
 * its manifest, in the flash .rodata. */

#ifdef __cplusplus
extern "C" {
#endif

extern const unsigned char devui_bundle[];
extern const unsigned long devui_bundle_size;
extern const unsigned char devui_manifest[];
extern const unsigned long devui_manifest_size;
/* The bundle's signature, 72 bytes (F3 T4.2, spec §13c.4): only when the build signed it (devui_pack.py --sign-key, or
 * the CMake variable DEVUI_SIGN_KEY); for devui_config_t.bundle_sig and bundle_sig_size. Unsigned, they do not exist,
 * and a reference to them fails at the link. */
extern const unsigned char devui_bundle_sig[];
extern const unsigned long devui_bundle_sig_size;

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_BUNDLE_H */
