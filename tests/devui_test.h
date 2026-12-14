#ifndef DEVUI_TEST_H
#define DEVUI_TEST_H

/* Minimal test harness: no dependencies, so the same tests run on the PC and in CI. */

#include <stdio.h>
#include <string.h>

static int devui_test_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            devui_test_failures++;                                                  \
        }                                                                           \
    } while (0)

#define CHECK_STREQ(a, b)                                                                     \
    do {                                                                                      \
        const char *a_ = (a);                                                                 \
        const char *b_ = (b);                                                                 \
        if (strcmp(a_, b_) != 0) {                                                            \
            fprintf(stderr, "%s:%d: CHECK_STREQ failed: \"%s\" != \"%s\"\n", __FILE__, __LINE__, \
                    a_, b_);                                                                  \
            devui_test_failures++;                                                            \
        }                                                                                     \
    } while (0)

#define TEST_RESULT()                                                    \
    (devui_test_failures == 0 ? (printf("ok\n"), 0)                      \
                              : (fprintf(stderr, "%d failure(s)\n", devui_test_failures), 1))

#endif /* DEVUI_TEST_H */
