/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "state.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STATE_FILE "state"
#define STATE_MAX_BYTES 128
#define BOOT_ID_PATH "/proc/sys/kernel/random/boot_id"

#define BURST_WINDOW_MS \
    ((int64_t)(STATE_RATE_BURST - 1) * STATE_RATE_INTERVAL_MS)
#define MAX_WAIT_MS                                                 \
    (STATE_RATE_BACKOFF_MS > STATE_RATE_INTERVAL_MS                 \
         ? STATE_RATE_BACKOFF_MS                                    \
         : STATE_RATE_INTERVAL_MS)
#define MAX_FUTURE_MS (BURST_WINDOW_MS + MAX_WAIT_MS)

void state_init(light_state_t *state)
{
    if (!state)
        return;
    state->value = 0;
    state->tat_ms = 0;
}

static int state_valid(const light_state_t *state)
{
    return state && state->value >= -100 && state->value <= 100 &&
           state->tat_ms >= 0;
}

static int state_restore(const light_state_t *state)
{
    if (state->value < 0)
        return -state->value;
    if (state->value > 0)
        return state->value;
    return 100;
}

int state_brightness(const light_state_t *state)
{
    if (!state || state->value == 0)
        return -1;
    return state->value > 0 ? state->value : 0;
}

int state_target(const light_state_t *state, light_command_t command, int value,
                 int *target)
{
    if (!state_valid(state) || !target)
        return -1;
    switch (command) {
    case LIGHT_OFF:
        *target = 0;
        return 0;
    case LIGHT_ON:
        *target = 100;
        return 0;
    case LIGHT_DIM:
        if (value < 0 || value > 100)
            return -1;
        *target = value;
        return 0;
    case LIGHT_TOGGLE:
        *target = state->value > 0 ? 0 : state_restore(state);
        return 0;
    }
    return -1;
}

void state_update(light_state_t *state, int brightness)
{
    if (!state_valid(state) || brightness < -1 || brightness > 100)
        return;
    if (brightness < 0)
        state->value = 0;
    else if (brightness == 0)
        state->value = -state_restore(state);
    else
        state->value = brightness;
}

int state_rate_valid(const light_state_t *state, int64_t now_ms)
{
    if (!state_valid(state) || now_ms < 0)
        return 0;
    if (state->tat_ms > now_ms && state->tat_ms - now_ms > MAX_FUTURE_MS)
        return 0;
    return 1;
}

int64_t state_rate_retry_ms(const light_state_t *state, int64_t now_ms)
{
    if (!state_rate_valid(state, now_ms))
        return STATE_RATE_INTERVAL_MS;
    if (state->tat_ms <= now_ms)
        return 0;
    int64_t ahead = state->tat_ms - now_ms;
    return ahead <= BURST_WINDOW_MS ? 0 : ahead - BURST_WINDOW_MS;
}

void state_rate_consume(light_state_t *state, int64_t now_ms)
{
    if (!state || now_ms < 0)
        return;
    int64_t base = state->tat_ms > now_ms ? state->tat_ms : now_ms;
    state->tat_ms = base > INT64_MAX - STATE_RATE_INTERVAL_MS
                        ? INT64_MAX
                        : base + STATE_RATE_INTERVAL_MS;
}

void state_rate_backoff(light_state_t *state, int64_t now_ms)
{
    if (!state || now_ms < 0)
        return;
    int64_t offset = BURST_WINDOW_MS + STATE_RATE_BACKOFF_MS;
    int64_t floor_tat =
        now_ms > INT64_MAX - offset ? INT64_MAX : now_ms + offset;
    if (state->tat_ms < floor_tat)
        state->tat_ms = floor_tat;
}

void state_rate_reset(light_state_t *state, int64_t now_ms)
{
    if (!state || now_ms < 0)
        return;
    int64_t offset = BURST_WINDOW_MS + STATE_RATE_INTERVAL_MS;
    state->tat_ms = now_ms > INT64_MAX - offset ? INT64_MAX : now_ms + offset;
}

static int valid_boot_id(const char *boot_id)
{
    if (!boot_id || boot_id[0] == '\0')
        return 0;
    size_t len = strlen(boot_id);
    if (len > STATE_BOOT_ID_MAX)
        return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)boot_id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') || c == '-' || c == '_'))
            return 0;
    }
    return 1;
}

int state_now_ms(int64_t *out_ms)
{
    struct timespec ts;

    if (!out_ms)
        return -1;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0 &&
        clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return -1;
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L ||
        (int64_t)ts.tv_sec > (INT64_MAX - 1000) / 1000)
        return -1;
    *out_ms = (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
    return 0;
}

int state_boot_id(char *buf, size_t len)
{
    char raw[STATE_BOOT_ID_MAX + 2];
    int fd;

    if (!buf || len < 5)
        return -1;
    fd = open(BOOT_ID_PATH, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t n = read(fd, raw, sizeof(raw) - 1);
        close(fd);
        if (n > 0) {
            if (raw[n - 1] == '\n')
                n--;
            if (n > 0 && (size_t)n < len) {
                raw[n] = '\0';
                if (valid_boot_id(raw)) {
                    memcpy(buf, raw, (size_t)n + 1);
                    return 0;
                }
            }
        }
    }
    memcpy(buf, "none", 5);
    return 0;
}

static int ensure_dir(const char *dir)
{
    char path[PATH_MAX];
    struct stat st;

    if (!dir || dir[0] == '\0' ||
        snprintf(path, sizeof(path), "%s", dir) >= (int)sizeof(path))
        return -1;
    for (char *p = path + 1;; p++) {
        if (*p != '/' && *p != '\0')
            continue;
        char saved = *p;
        *p = '\0';
        if (mkdir(path, 0700) != 0 && errno != EEXIST)
            return -1;
        if (saved == '\0')
            break;
        *p = saved;
    }
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) ||
        st.st_uid != geteuid() || (st.st_mode & (mode_t)0077) != 0) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

int state_lock(const char *dir)
{
    if (ensure_dir(dir) != 0)
        return -1;
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

state_load_t state_load(const char *dir, int64_t now_ms, const char *boot_id,
                        light_state_t *state)
{
    char path[PATH_MAX];
    char buf[STATE_MAX_BYTES];
    char file_boot[STATE_BOOT_ID_MAX + 1];
    struct stat st;
    ssize_t n;
    int fd;

    if (state)
        state_init(state);
    if (!dir || !state || now_ms < 0 || !valid_boot_id(boot_id)) {
        errno = EINVAL;
        return STATE_UNSAFE;
    }
    if (snprintf(path, sizeof(path), "%s/%s", dir, STATE_FILE) >=
        (int)sizeof(path)) {
        errno = ENAMETOOLONG;
        return STATE_UNSAFE;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return errno == ENOENT ? STATE_MISSING : STATE_UNSAFE;
    if (fstat(fd, &st) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return STATE_UNSAFE;
    }
    if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & (mode_t)0077) != 0) {
        close(fd);
        errno = EACCES;
        return STATE_UNSAFE;
    }
    if (st.st_size <= 0 || st.st_size >= STATE_MAX_BYTES) {
        close(fd);
        return STATE_CORRUPT;
    }
    n = read(fd, buf, (size_t)st.st_size);
    if (n != st.st_size) {
        int saved = errno;
        close(fd);
        errno = saved ? saved : EIO;
        return n < 0 ? STATE_UNSAFE : STATE_CORRUPT;
    }
    close(fd);
    if (memchr(buf, '\0', (size_t)n) != NULL)
        return STATE_CORRUPT;
    buf[n] = '\0';

    /* Line 1: state=<-100..100>\n */
    if (strncmp(buf, "state=", 6) != 0)
        return STATE_CORRUPT;
    const char *p = buf + 6;
    if (!((*p >= '0' && *p <= '9') || (*p == '-' && p[1] >= '0' && p[1] <= '9')))
        return STATE_CORRUPT;
    char *end = NULL;
    errno = 0;
    long val = strtol(p, &end, 10);
    if (errno != 0 || end == p || end[0] != '\n' || val < -100 || val > 100)
        return STATE_CORRUPT;

    /* Line 2: boot=<id>\n */
    p = end + 1;
    if (strncmp(p, "boot=", 5) != 0)
        return STATE_CORRUPT;
    p += 5;
    const char *nl = strchr(p, '\n');
    if (!nl)
        return STATE_CORRUPT;
    size_t blen = (size_t)(nl - p);
    if (blen == 0 || blen > STATE_BOOT_ID_MAX)
        return STATE_CORRUPT;
    memcpy(file_boot, p, blen);
    file_boot[blen] = '\0';
    if (!valid_boot_id(file_boot))
        return STATE_CORRUPT;

    /* Line 3: tat_ms=<non-negative int64>\n */
    p = nl + 1;
    if (strncmp(p, "tat_ms=", 7) != 0)
        return STATE_CORRUPT;
    p += 7;
    if (p[0] < '0' || p[0] > '9')
        return STATE_CORRUPT;
    errno = 0;
    long long tat = strtoll(p, &end, 10);
    if (errno != 0 || end == p || end[0] != '\n' || end[1] != '\0' || tat < 0)
        return STATE_CORRUPT;

    if (strcmp(file_boot, boot_id) != 0) {
        state->value = (int)val;
        state->tat_ms = 0;
        return STATE_NEW_BOOT;
    }

    light_state_t parsed = {(int)val, (int64_t)tat};
    if (!state_rate_valid(&parsed, now_ms))
        return STATE_CORRUPT;
    *state = parsed;
    return STATE_OK;
}

int state_save(const char *dir, const light_state_t *state,
               const char *boot_id)
{
    char path[PATH_MAX];
    char temp[PATH_MAX];
    char payload[STATE_MAX_BYTES];
    int len;
    int fd = -1;

    if (!state_valid(state) || !valid_boot_id(boot_id) || ensure_dir(dir) != 0)
        return -1;
    if (snprintf(path, sizeof(path), "%s/%s", dir, STATE_FILE) >=
            (int)sizeof(path) ||
        snprintf(temp, sizeof(temp), "%s/.state.XXXXXX", dir) >=
            (int)sizeof(temp)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    len = snprintf(payload, sizeof(payload), "state=%d\nboot=%s\ntat_ms=%lld\n",
                   state->value, boot_id, (long long)state->tat_ms);
    if (len <= 0 || len >= (int)sizeof(payload)) {
        errno = EINVAL;
        return -1;
    }
    fd = mkstemp(temp);
    if (fd < 0)
        return -1;
    if (fchmod(fd, 0600) != 0)
        goto fail;
    size_t written = 0;
    while (written < (size_t)len) {
        ssize_t rc = write(fd, payload + written, (size_t)len - written);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            goto fail;
        }
        written += (size_t)rc;
    }
    if (fsync(fd) != 0)
        goto fail;
    if (close(fd) != 0) {
        fd = -1;
        goto fail;
    }
    fd = -1;
    if (rename(temp, path) != 0)
        goto fail;
    return 0;

fail: {
    int saved = errno;
    if (fd >= 0)
        close(fd);
    unlink(temp);
    errno = saved;
    return -1;
}
}
