/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef AWELC_H
#define AWELC_H

#include <stddef.h>
#include <stdint.h>

#define AWELC_VENDOR_ID 0x187c
#define AWELC_PRODUCT_ID 0x0550
#define AWELC_REPORT_SIZE 33
#define AWELC_MAX_ZONES_PER_REPORT 28
#define AWELC_DEFAULT_TIMEOUT_MS 1000
#define AWELC_DEFAULT_DELAY_MS 15
#define AWELC_DEFAULT_POLL_MS 2

typedef struct awelc awelc_t;

typedef struct {
    uint16_t platform_id;
    uint8_t zone_count;
    char firmware[16];
} awelc_info_t;

enum awelc_result {
    AWELC_OK = 0,
    AWELC_ERR_NOT_FOUND = 1,
    AWELC_ERR_ACCESS = 2,
    AWELC_ERR_USB = 3,
    AWELC_ERR_PROTOCOL = 4,
    AWELC_ERR_ARGUMENT = 5
};

/* Timings are per command; 0 selects the compiled-in default. */
typedef struct {
    int timeout_ms;
    int delay_ms;
    int poll_ms;
} awelc_timing_t;

awelc_t *awelc_open(int *result, char *err, size_t errlen);
void awelc_close(awelc_t *dev);

int awelc_configuration(awelc_t *dev, const awelc_timing_t *timing,
                        awelc_info_t *info, char *err, size_t errlen);
int awelc_firmware(awelc_t *dev, const awelc_timing_t *timing, char *buf,
                   size_t buflen, char *err, size_t errlen);
int awelc_set_brightness(awelc_t *dev, const awelc_timing_t *timing,
                         const awelc_info_t *info, int percent, int fail_dark,
                         char *err, size_t errlen);

#endif /* AWELC_H */
