/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * AW-ELC transport: the small, rate-sensitive USB protocol used by the
 * Alienware Aurora ACT1250 chassis lighting controller.
 *
 * Protocol learned from the GPL-3.0-or-later alien-lights project by
 * Jake Laney and from OpenRGB's Alienware controller.
 */
#include "awelc.h"

#include <errno.h>
#include <glob.h>
#include <libusb.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define AWELC_INTERFACE 0
#define AWELC_REPORT_REQUEST_TYPE_OUT 0x21
#define AWELC_REPORT_REQUEST_OUT 0x09
#define AWELC_REPORT_VALUE_OUT 0x0202
#define AWELC_REPORT_REQUEST_TYPE_IN 0xA1
#define AWELC_REPORT_REQUEST_IN 0x01
#define AWELC_REPORT_VALUE_IN 0x0101
#define AWELC_COMMAND_HEADER 0x20
#define AWELC_COMMAND_CONFIG 0x02
#define AWELC_COMMAND_FIRMWARE 0x00
#define AWELC_COMMAND_DIM 0x26

struct awelc {
    libusb_context *context;
    libusb_device_handle *handle;
    int claimed;
};

static void set_error(char *err, size_t errlen, const char *fmt, ...)
{
    va_list args;

    if (!err || errlen == 0)
        return;
    va_start(args, fmt);
    vsnprintf(err, errlen, fmt, args);
    va_end(args);
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Check sysfs so we can tell "no controller" from "controller present but
 * the user may not open it". Never touches the device node. */
static int device_present(void)
{
    glob_t paths;
    int present = 0;

    memset(&paths, 0, sizeof(paths));
    if (glob("/sys/bus/usb/devices/*/idVendor", GLOB_NOSORT, NULL, &paths) != 0)
        return 0;

    for (size_t i = 0; i < paths.gl_pathc; i++) {
        char product_path[512];
        char vendor[8] = {0};
        char product[8] = {0};
        FILE *file;

        file = fopen(paths.gl_pathv[i], "r");
        if (!file)
            continue;
        if (fgets(vendor, sizeof(vendor), file) == NULL) {
            fclose(file);
            continue;
        }
        fclose(file);

        if (strtoul(vendor, NULL, 16) != AWELC_VENDOR_ID)
            continue;

        snprintf(product_path, sizeof(product_path), "%s", paths.gl_pathv[i]);
        char *slash = strrchr(product_path, '/');
        if (!slash)
            continue;
        snprintf(slash + 1, sizeof(product_path) - (size_t)(slash + 1 - product_path),
                 "idProduct");

        file = fopen(product_path, "r");
        if (!file)
            continue;
        if (fgets(product, sizeof(product), file) != NULL &&
            strtoul(product, NULL, 16) == AWELC_PRODUCT_ID)
            present = 1;
        fclose(file);
        if (present)
            break;
    }

    globfree(&paths);
    return present;
}

awelc_t *awelc_open(int *result, char *err, size_t errlen)
{
    awelc_t *dev = calloc(1, sizeof(*dev));
    int rc;

    if (result)
        *result = AWELC_ERR_USB;
    if (!dev) {
        set_error(err, errlen, "out of memory");
        return NULL;
    }

    rc = libusb_init(&dev->context);
    if (rc != LIBUSB_SUCCESS) {
        set_error(err, errlen, "initialize libusb: %s", libusb_error_name(rc));
        free(dev);
        return NULL;
    }

    dev->handle = libusb_open_device_with_vid_pid(dev->context, AWELC_VENDOR_ID,
                                                  AWELC_PRODUCT_ID);
    if (!dev->handle) {
        if (device_present()) {
            set_error(err, errlen,
                      "AW-ELC is present but its USB node is not writable; install "
                      "the udev rule (sudo ./install-udev.sh)");
            if (result)
                *result = AWELC_ERR_ACCESS;
        } else {
            set_error(err, errlen, "Alienware AW-ELC controller was not found");
            if (result)
                *result = AWELC_ERR_NOT_FOUND;
        }
        libusb_exit(dev->context);
        free(dev);
        return NULL;
    }

    /* usbhid claims the interface. Let libusb reattach it on close. */
    rc = libusb_set_auto_detach_kernel_driver(dev->handle, 1);
    if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_NOT_SUPPORTED) {
        set_error(err, errlen, "configure HID detach: %s", libusb_error_name(rc));
        libusb_close(dev->handle);
        libusb_exit(dev->context);
        free(dev);
        return NULL;
    }

    rc = libusb_claim_interface(dev->handle, AWELC_INTERFACE);
    if (rc != LIBUSB_SUCCESS) {
        if (rc == LIBUSB_ERROR_BUSY) {
            int detached = libusb_kernel_driver_active(dev->handle, AWELC_INTERFACE);
            if (detached == 1) {
                rc = libusb_detach_kernel_driver(dev->handle, AWELC_INTERFACE);
                if (rc == LIBUSB_SUCCESS)
                    rc = libusb_claim_interface(dev->handle, AWELC_INTERFACE);
            }
        }
        if (rc != LIBUSB_SUCCESS) {
            set_error(err, errlen, "claim AW-ELC interface: %s", libusb_error_name(rc));
            libusb_close(dev->handle);
            libusb_exit(dev->context);
            free(dev);
            return NULL;
        }
    }
    dev->claimed = 1;

    if (result)
        *result = AWELC_OK;
    return dev;
}

void awelc_close(awelc_t *dev)
{
    if (!dev)
        return;
    if (dev->handle) {
        if (dev->claimed)
            libusb_release_interface(dev->handle, AWELC_INTERFACE);
        libusb_close(dev->handle);
    }
    if (dev->context)
        libusb_exit(dev->context);
    free(dev);
}

/*
 * Send one report and wait until the controller echoes the command back.
 * The controller is rate-sensitive, so we keep a small minimum gap before
 * the first read and poll politely instead of reading in a tight loop.
 * This is the main reason the C helper is faster than the reference CLI:
 * the reference sleeps a fixed 70 ms after every report.
 */
static int send_report(awelc_t *dev, const uint8_t *payload, size_t len,
                       const uint8_t *expected, size_t expected_len,
                       const awelc_timing_t *timing, uint8_t *response,
                       char *err, size_t errlen)
{
    uint8_t output[AWELC_REPORT_SIZE];
    uint8_t input[AWELC_REPORT_SIZE];
    int timeout_ms = timing && timing->timeout_ms > 0 ? timing->timeout_ms
                                                      : AWELC_DEFAULT_TIMEOUT_MS;
    int delay_ms = timing && timing->delay_ms >= 0 ? timing->delay_ms
                                                   : AWELC_DEFAULT_DELAY_MS;
    int poll_ms = timing && timing->poll_ms > 0 ? timing->poll_ms
                                                : AWELC_DEFAULT_POLL_MS;
    int64_t deadline;
    int rc;

    if (len == 0 || len > AWELC_REPORT_SIZE)
        return AWELC_ERR_ARGUMENT;

    memset(output, 0, sizeof(output));
    for (size_t i = 0; i < len; i++)
        output[i] = payload[i];

    rc = libusb_control_transfer(dev->handle, AWELC_REPORT_REQUEST_TYPE_OUT,
                                 AWELC_REPORT_REQUEST_OUT, AWELC_REPORT_VALUE_OUT, 0,
                                 output, AWELC_REPORT_SIZE, (unsigned)timeout_ms);
    if (rc < 0) {
        set_error(err, errlen, "send controller report: %s", libusb_error_name(rc));
        return AWELC_ERR_USB;
    }
    if (rc != AWELC_REPORT_SIZE) {
        set_error(err, errlen, "short controller write: %d of %d bytes", rc,
                  AWELC_REPORT_SIZE);
        return AWELC_ERR_PROTOCOL;
    }

    if (delay_ms > 0)
        usleep((useconds_t)delay_ms * 1000);

    deadline = monotonic_ms() + timeout_ms;
    for (;;) {
        int64_t remaining = deadline - monotonic_ms();
        int wait_ms;

        if (remaining <= 0)
            break;
        wait_ms = remaining > 50 ? 50 : (int)remaining;

        memset(input, 0, sizeof(input));
        rc = libusb_control_transfer(dev->handle, AWELC_REPORT_REQUEST_TYPE_IN,
                                     AWELC_REPORT_REQUEST_IN, AWELC_REPORT_VALUE_IN, 0,
                                     input, AWELC_REPORT_SIZE, (unsigned)wait_ms);
        if (rc == AWELC_REPORT_SIZE) {
            if (memcmp(input, expected, expected_len) == 0) {
                if (response)
                    memcpy(response, input, AWELC_REPORT_SIZE);
                return AWELC_OK;
            }
        } else if (rc < 0 && rc != LIBUSB_ERROR_TIMEOUT) {
            set_error(err, errlen, "read controller report: %s",
                      libusb_error_name(rc));
            return AWELC_ERR_USB;
        }
        usleep((useconds_t)poll_ms * 1000);
    }

    set_error(err, errlen,
              "controller did not acknowledge command 0x%02x within %d ms",
              expected_len > 1 ? expected[1] : 0, timeout_ms);
    return AWELC_ERR_PROTOCOL;
}

static int read_report(awelc_t *dev, const awelc_timing_t *timing,
                       uint8_t subcommand, uint8_t *response, char *err,
                       size_t errlen)
{
    const uint8_t payload[] = {0x03, AWELC_COMMAND_HEADER, subcommand};
    const uint8_t expected[] = {0x03, AWELC_COMMAND_HEADER, subcommand};

    return send_report(dev, payload, sizeof(payload), expected, sizeof(expected),
                       timing, response, err, errlen);
}

int awelc_configuration(awelc_t *dev, const awelc_timing_t *timing,
                        awelc_info_t *info, char *err, size_t errlen)
{
    uint8_t response[AWELC_REPORT_SIZE];
    int rc = read_report(dev, timing, AWELC_COMMAND_CONFIG, response, err, errlen);

    if (rc != AWELC_OK)
        return rc;

    info->platform_id = (uint16_t)((response[3] << 8) | response[4]);
    info->zone_count = response[5];
    if (info->zone_count < 1) {
        set_error(err, errlen, "controller reported an invalid segment count: %u",
                  info->zone_count);
        return AWELC_ERR_PROTOCOL;
    }
    return AWELC_OK;
}

int awelc_firmware(awelc_t *dev, const awelc_timing_t *timing, char *buf,
                   size_t buflen, char *err, size_t errlen)
{
    uint8_t response[AWELC_REPORT_SIZE];
    int rc = read_report(dev, timing, AWELC_COMMAND_FIRMWARE, response, err, errlen);

    if (rc != AWELC_OK)
        return rc;

    snprintf(buf, buflen, "%u.%u.%u", response[3], response[4], response[5]);
    return AWELC_OK;
}

static int set_brightness_once(awelc_t *dev, const awelc_timing_t *timing,
                               const awelc_info_t *info, int percent, char *err,
                               size_t errlen)
{
    uint8_t dim = (uint8_t)(100 - percent);

    for (unsigned start = 0; start < info->zone_count;
         start += AWELC_MAX_ZONES_PER_REPORT) {
        uint8_t payload[AWELC_REPORT_SIZE];
        uint8_t expected[] = {0x03, AWELC_COMMAND_DIM, dim};
        unsigned count = info->zone_count - start;

        if (count > AWELC_MAX_ZONES_PER_REPORT)
            count = AWELC_MAX_ZONES_PER_REPORT;

        memset(payload, 0, sizeof(payload));
        payload[0] = 0x03;
        payload[1] = AWELC_COMMAND_DIM;
        payload[2] = dim;
        payload[3] = (uint8_t)(count >> 8);
        payload[4] = (uint8_t)(count & 0xFF);
        for (unsigned i = 0; i < count; i++)
            payload[5 + i] = (uint8_t)(start + i);

        char reason[192] = {0};
        int rc = send_report(dev, payload, 5 + count, expected, sizeof(expected),
                             timing, NULL, reason, sizeof(reason));
        if (rc != AWELC_OK) {
            set_error(err, errlen, "segments %u-%u: %s", start, start + count - 1,
                      reason);
            return rc;
        }
    }
    return AWELC_OK;
}

int awelc_set_brightness(awelc_t *dev, const awelc_timing_t *timing,
                         const awelc_info_t *info, int percent, int fail_dark,
                         char *err, size_t errlen)
{
    char detail[256] = {0};
    int rc;

    if (percent < 0 || percent > 100)
        return AWELC_ERR_ARGUMENT;
    if (info->zone_count == 0)
        return AWELC_ERR_ARGUMENT;

    rc = set_brightness_once(dev, timing, info, percent, detail, sizeof(detail));
    if (rc == AWELC_OK)
        return AWELC_OK;

    if (fail_dark && percent != 0) {
        char dark_err[256] = {0};
        if (set_brightness_once(dev, timing, info, 0, dark_err,
                                sizeof(dark_err)) == AWELC_OK)
            set_error(err, errlen, "%s; lighting was turned off instead", detail);
        else
            set_error(err, errlen, "%s; fail-dark also failed: %s", detail,
                      dark_err);
    } else {
        set_error(err, errlen, "%s", detail);
    }
    return rc;
}
