/* Minimal test helper: CHECK(cond) records a failure with file:line and keeps going. */
#ifndef OTB_CHECK_H
#define OTB_CHECK_H

#include <stdio.h>

static int check_fail_count;
static int check_pass_count;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) {                                                              \
            check_pass_count++;                                                  \
        } else {                                                                 \
            check_fail_count++;                                                  \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define CHECK_EQ_U(a, b)                                                         \
    do {                                                                         \
        unsigned long long va_ = (unsigned long long)(a), vb_ = (unsigned long long)(b); \
        if (va_ == vb_) {                                                        \
            check_pass_count++;                                                  \
        } else {                                                                 \
            check_fail_count++;                                                  \
            fprintf(stderr, "%s:%d: %s == %s failed: %llu vs %llu\n", __FILE__, __LINE__, #a, #b, va_, vb_); \
        }                                                                        \
    } while (0)

#define CHECK_DONE(name)                                                         \
    do {                                                                         \
        printf("%-16s %3d checks, %d failed\n", name, check_pass_count + check_fail_count, check_fail_count); \
        return check_fail_count ? 1 : 0;                                         \
    } while (0)

#endif
