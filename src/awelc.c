/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * AW-ELC transport for the Alienware Aurora ACT1250 chassis lighting.
 * Protocol learned from JakeLaney/alien-lights (GPL-3.0-or-later) and OpenRGB.
 */
#include "awelc.h"

#include <libusb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define AWELC_INTERFACE 0
#define AWELC_REPORT_SIZE 33
#define AWELC_ZONES 70
#define AWELC_MAX_ZONES 28
#define AWELC_TIMEOUT_MS 1000
#define AWELC_DELAY_MS 15
#define AWELC_POLL_MS 2
#define AWELC_CMD_DIM 0x26

typedef struct {
    libusb_context *context;
    libusb_device_handle *handle;
    int claimed;
} awelc_t;

static void set_error(char *err, size_t errlen, const char *fmt, ...)
{
    va_list args;

    if (!err || errlen == 0)
        return;
    va_start(args, fmt);
    vsnprintf(err, errlen, fmt, args);
    va_end(args);
}

static void close_device(awelc_t *dev)
{
    if (dev->handle) {
        if (dev->claimed)
            libusb_release_interface(dev->handle, AWELC_INTERFACE);
        libusb_close(dev->handle);
    }
    if (dev->context)
        libusb_exit(dev->context);
}

static awelc_result_t open_device(awelc_t *dev, int claim, char *err,
                                  size_t errlen)
{
    libusb_device **list = NULL;
    ssize_t count;
    int found = 0;
    int open_rc = LIBUSB_ERROR_OTHER;
    int rc;

    memset(dev, 0, sizeof(*dev));
    rc = libusb_init(&dev->context);
    if (rc != LIBUSB_SUCCESS) {
        set_error(err, errlen, "initialize USB: %s", libusb_error_name(rc));
        return AWELC_ERROR;
    }
    count = libusb_get_device_list(dev->context, &list);
    if (count < 0) {
        set_error(err, errlen, "list USB devices: %s",
                  libusb_error_name((int)count));
        return AWELC_ERROR;
    }
    for (ssize_t i = 0; i < count; i++) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != 0 ||
            desc.idVendor != AWELC_VENDOR_ID ||
            desc.idProduct != AWELC_PRODUCT_ID)
            continue;
        found = 1;
        open_rc = libusb_open(list[i], &dev->handle);
        if (open_rc == LIBUSB_SUCCESS)
            break;
        dev->handle = NULL;
    }
    libusb_free_device_list(list, 1);

    if (!dev->handle) {
        if (!found) {
            set_error(err, errlen, "Alienware AW-ELC controller not found");
            return AWELC_NOT_FOUND;
        }
        if (open_rc == LIBUSB_ERROR_ACCESS) {
            set_error(err, errlen,
                      "AW-ELC is present but not writable; install the udev rule");
            return AWELC_ACCESS;
        }
        set_error(err, errlen, "open AW-ELC: %s", libusb_error_name(open_rc));
        return AWELC_ERROR;
    }
    if (!claim)
        return AWELC_OK;

    rc = libusb_set_auto_detach_kernel_driver(dev->handle, 1);
    if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_NOT_SUPPORTED) {
        set_error(err, errlen, "configure HID detach: %s",
                  libusb_error_name(rc));
        return AWELC_ERROR;
    }
    rc = libusb_claim_interface(dev->handle, AWELC_INTERFACE);
    if (rc != LIBUSB_SUCCESS) {
        set_error(err, errlen, "claim AW-ELC interface: %s",
                  libusb_error_name(rc));
        return AWELC_ERROR;
    }
    dev->claimed = 1;
    return AWELC_OK;
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;

    return clock_gettime(CLOCK_MONOTONIC, &ts) == 0
               ? (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000
               : 0;
}

/*
 * One 33-byte report out, wait 15 ms (what OpenRGB uses for output reports on
 * this controller), then poll briefly for the exact echoed acknowledgement.
 */
static awelc_result_t send_report(awelc_t *dev, const uint8_t *payload,
                                  size_t len, const uint8_t *expected,
                                  size_t expected_len, char *err, size_t errlen)
{
    uint8_t output[AWELC_REPORT_SIZE] = {0};
    uint8_t input[AWELC_REPORT_SIZE] = {0};
    int64_t deadline;
    int rc;

    if (len > sizeof(output) || expected_len > sizeof(input)) {
        set_error(err, errlen, "invalid report length");
        return AWELC_ERROR;
    }
    memcpy(output, payload, len);
    rc = libusb_control_transfer(dev->handle, 0x21, 0x09, 0x0202, 0, output,
                                 sizeof(output), AWELC_TIMEOUT_MS);
    if (rc != AWELC_REPORT_SIZE) {
        set_error(err, errlen, "send controller report: %s",
                  rc < 0 ? libusb_error_name(rc) : "short write");
        return AWELC_ERROR;
    }
    usleep(AWELC_DELAY_MS * 1000);
    deadline = monotonic_ms() + AWELC_TIMEOUT_MS;
    for (;;) {
        int64_t remaining = deadline - monotonic_ms();
        unsigned wait_ms =
            remaining > 50 ? 50 : remaining > 0 ? (unsigned)remaining : 1;
        rc = libusb_control_transfer(dev->handle, 0xA1, 0x01, 0x0101, 0,
                                     input, sizeof(input), wait_ms);
        if (rc == AWELC_REPORT_SIZE &&
            memcmp(input, expected, expected_len) == 0)
            return AWELC_OK;
        if (rc < 0 && rc != LIBUSB_ERROR_TIMEOUT) {
            set_error(err, errlen, "read controller acknowledgement: %s",
                      libusb_error_name(rc));
            return AWELC_ERROR;
        }
        if (monotonic_ms() >= deadline)
            break;
        usleep(AWELC_POLL_MS * 1000);
    }
    set_error(err, errlen, "controller did not acknowledge command 0x%02x",
              expected_len > 1 ? expected[1] : 0);
    return AWELC_ERROR;
}

static awelc_result_t send_level(awelc_t *dev, int percent, char *err,
                                 size_t errlen)
{
    for (unsigned start = 0; start < AWELC_ZONES; start += AWELC_MAX_ZONES) {
        unsigned count = AWELC_ZONES - start;
        if (count > AWELC_MAX_ZONES)
            count = AWELC_MAX_ZONES;
        uint8_t payload[AWELC_REPORT_SIZE] = {
            0x03, AWELC_CMD_DIM, (uint8_t)(100 - percent),
            (uint8_t)(count >> 8u), (uint8_t)(count & 0xFFu)};
        const uint8_t expected[] = {0x03, AWELC_CMD_DIM,
                                    (uint8_t)(100 - percent)};
        for (unsigned i = 0; i < count; i++)
            payload[5 + i] = (uint8_t)(start + i);
        awelc_result_t result = send_report(dev, payload, 5 + count, expected,
                                            sizeof(expected), err, errlen);
        if (result != AWELC_OK)
            return result;
    }
    return AWELC_OK;
}

awelc_result_t awelc_probe(char *err, size_t errlen)
{
    awelc_t dev;
    awelc_result_t result = open_device(&dev, 0, err, errlen);
    close_device(&dev);
    return result;
}

awelc_result_t awelc_set_brightness(int percent, char *err, size_t errlen)
{
    awelc_t dev;
    awelc_result_t result;
    char detail[256] = {0};
    char dark[256] = {0};

    if (percent < 0 || percent > 100) {
        set_error(err, errlen, "invalid brightness");
        return AWELC_ERROR;
    }
    result = open_device(&dev, 1, err, errlen);
    if (result != AWELC_OK) {
        close_device(&dev);
        return result;
    }
    result = send_level(&dev, percent, detail, sizeof(detail));
    if (result == AWELC_OK) {
        close_device(&dev);
        return AWELC_OK;
    }
    if (percent > 0 &&
        send_level(&dev, 0, dark, sizeof(dark)) == AWELC_OK) {
        set_error(err, errlen, "%s; lighting was turned off instead", detail);
        close_device(&dev);
        return AWELC_WRITE_FAILED_OFF;
    }
    if (percent > 0)
        set_error(err, errlen, "%s; fail-dark also failed: %s", detail, dark);
    else
        set_error(err, errlen, "%s", detail);
    close_device(&dev);
    return AWELC_WRITE_UNKNOWN;
}
