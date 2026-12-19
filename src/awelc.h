/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef AWELC_H
#define AWELC_H

#include <stddef.h>

#define AWELC_VENDOR_ID 0x187c
#define AWELC_PRODUCT_ID 0x0550

typedef enum {
    AWELC_OK = 0,
    AWELC_WRITE_FAILED_OFF, /* target failed, fail-dark succeeded */
    AWELC_WRITE_UNKNOWN,    /* target and fail-dark failed */
    AWELC_NOT_FOUND,
    AWELC_ACCESS,
    AWELC_ERROR
} awelc_result_t;

awelc_result_t awelc_probe(char *err, size_t errlen);
awelc_result_t awelc_set_brightness(int percent, char *err, size_t errlen);

#endif /* AWELC_H */
