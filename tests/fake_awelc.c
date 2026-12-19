/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "awelc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *mode(void)
{
    const char *value = getenv("FAKE_USB");
    return value ? value : "ok";
}

awelc_result_t awelc_probe(char *err, size_t errlen)
{
    if (strcmp(mode(), "missing") == 0) {
        snprintf(err, errlen, "Alienware AW-ELC controller not found");
        return AWELC_NOT_FOUND;
    }
    if (strcmp(mode(), "denied") == 0) {
        snprintf(err, errlen, "AW-ELC is present but not writable");
        return AWELC_ACCESS;
    }
    return AWELC_OK;
}

awelc_result_t awelc_set_brightness(int percent, char *err, size_t errlen)
{
    const char *value = mode();
    if (strcmp(value, "missing") == 0) {
        snprintf(err, errlen, "Alienware AW-ELC controller not found");
        return AWELC_NOT_FOUND;
    }
    if (strcmp(value, "denied") == 0) {
        snprintf(err, errlen, "AW-ELC is present but not writable");
        return AWELC_ACCESS;
    }
    if (strcmp(value, "dark") == 0 && percent > 0) {
        snprintf(err, errlen, "write failed; lighting was turned off instead");
        return AWELC_WRITE_FAILED_OFF;
    }
    if (strcmp(value, "dark") == 0 || strcmp(value, "unknown") == 0) {
        snprintf(err, errlen, "write failed; fail-dark also failed");
        return AWELC_WRITE_UNKNOWN;
    }
    return AWELC_OK;
}
