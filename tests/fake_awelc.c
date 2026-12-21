/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "awelc.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *mode(void)
{
    const char *value = getenv("FAKE_USB");
    return value ? value : "ok";
}

static void log_write(int percent)
{
    const char *path = getenv("FAKE_USB_LOG");
    if (!path || path[0] == '\0')
        return;
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    char line[32];
    int len = snprintf(line, sizeof(line), "write %d\n", percent);
    if (len > 0 && len < (int)sizeof(line)) {
        ssize_t unused = write(fd, line, (size_t)len);
        (void)unused;
    }
    close(fd);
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
    const char *freeze = getenv("FAKE_USB_FREEZE_DIR");

    log_write(percent);
    if (freeze && freeze[0] == '/')
        (void)chmod(freeze, 0500);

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
