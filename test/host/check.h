#pragma once
/* Minimal assertion helpers for the host tests. */
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failures++;                                                        \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define CHECK_STR(got, want)                                                     \
    do {                                                                         \
        g_checks++;                                                              \
        if (strcmp((got), (want)) != 0) {                                        \
            g_failures++;                                                        \
            fprintf(stderr, "%s:%d: got \"%s\", want \"%s\"\n", __FILE__, __LINE__, (got), (want)); \
        }                                                                        \
    } while (0)

#define TEST_MAIN_END(name)                                                      \
    do {                                                                         \
        printf("%-16s %d checks, %d failures\n", (name), g_checks, g_failures);  \
        return g_failures ? 1 : 0;                                               \
    } while (0)
