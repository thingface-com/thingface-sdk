#ifndef DEVUI_VERSION_H
#define DEVUI_VERSION_H

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_VERSION_MAJOR 1
#define DEVUI_VERSION_MINOR 18
#define DEVUI_VERSION_PATCH 1

/* SDK version as "MAJOR.MINOR.PATCH". The string is static and never freed. */
const char *devui_version(void);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_VERSION_H */
