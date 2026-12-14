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
#include <sys/types.h>
#include <unistd.h>

#define STATE_FILE "state"
#define LOCK_FILE "lock"
#define STATE_MAX_BYTES 4096
#define STATE_VERSION 1

void state_init(light_state_t *state)
{
    memset(state, 0, sizeof(*state));
    state->mode = LIGHT_UNKNOWN;
    state->brightness = -1;
    state->last_nonzero = 100;
    state->zone_count = 0;
    state->platform_id = 0;
}

const char *state_mode_name(light_mode_t mode)
{
    switch (mode) {
    case LIGHT_OFF:
        return "off";
    case LIGHT_ON:
        return "on";
    case LIGHT_DIM:
        return "dim";
    case LIGHT_UNKNOWN:
    default:
        return "unknown";
    }
}

int state_parse_mode(const char *name, light_mode_t *mode)
{
    if (strcmp(name, "off") == 0)
        *mode = LIGHT_OFF;
    else if (strcmp(name, "on") == 0)
        *mode = LIGHT_ON;
    else if (strcmp(name, "dim") == 0)
        *mode = LIGHT_DIM;
    else if (strcmp(name, "unknown") == 0)
        *mode = LIGHT_UNKNOWN;
    else
        return -1;
    return 0;
}

int state_valid(const light_state_t *state)
{
    if (!state)
        return 0;

    switch (state->mode) {
    case LIGHT_UNKNOWN:
        if (state->brightness != -1)
            return 0;
        break;
    case LIGHT_OFF:
        if (state->brightness != 0)
            return 0;
        break;
    case LIGHT_ON:
        if (state->brightness != 100)
            return 0;
        break;
    case LIGHT_DIM:
        if (state->brightness < 1 || state->brightness > 99)
            return 0;
        break;
    default:
        return 0;
    }

    if (state->last_nonzero < 1 || state->last_nonzero > 100)
        return 0;
    if (state->zone_count < 0 || state->zone_count > 255)
        return 0;
    return 1;
}

int state_apply(const light_state_t *in, light_command_t command, int value,
                light_state_t *out)
{
    light_state_t next;

    if (!in || !out || !state_valid(in))
        return -1;

    next = *in;
    switch (command) {
    case LIGHT_CMD_OFF:
        next.mode = LIGHT_OFF;
        next.brightness = 0;
        break;
    case LIGHT_CMD_ON:
        next.mode = LIGHT_ON;
        next.brightness = 100;
        next.last_nonzero = 100;
        break;
    case LIGHT_CMD_DIM:
        if (value < 0 || value > 100)
            return -1;
        if (value == 0) {
            next.mode = LIGHT_OFF;
            next.brightness = 0;
        } else if (value == 100) {
            next.mode = LIGHT_ON;
            next.brightness = 100;
            next.last_nonzero = 100;
        } else {
            next.mode = LIGHT_DIM;
            next.brightness = value;
            next.last_nonzero = value;
        }
        break;
    case LIGHT_CMD_TOGGLE:
        if (in->mode == LIGHT_OFF || in->mode == LIGHT_UNKNOWN) {
            int restore = in->last_nonzero;
            if (restore < 1 || restore > 100)
                restore = 100;
            next.brightness = restore;
            next.mode = restore == 100 ? LIGHT_ON : LIGHT_DIM;
        } else {
            next.mode = LIGHT_OFF;
            next.brightness = 0;
        }
        break;
    default:
        return -1;
    }

    if (!state_valid(&next))
        return -1;
    *out = next;
    return 0;
}

int state_ensure_dir(const char *dir)
{
    char path[PATH_MAX];
    struct stat st;
    size_t len;

    if (!dir || dir[0] == '\0')
        return -1;
    len = strlen(dir);
    if (len >= sizeof(path))
        return -1;
    memcpy(path, dir, len + 1);

    for (char *p = path + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(path, 0700) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(path, 0700) != 0 && errno != EEXIST)
        return -1;

    /* Refuse a symlinked or foreign-owned state directory. */
    if (lstat(dir, &st) != 0)
        return -1;
    if (!S_ISDIR(st.st_mode))
        return -1;
    if (st.st_uid != geteuid())
        return -1;
    return 0;
}

int state_lock(const char *dir)
{
    char path[PATH_MAX];
    int fd;

    if (state_ensure_dir(dir) != 0)
        return -1;
    if (snprintf(path, sizeof(path), "%s/%s", dir, LOCK_FILE) >= (int)sizeof(path))
        return -1;

    fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int parse_int(const char *text, long min, long max, long *out)
{
    char *end = NULL;
    long value;

    errno = 0;
    value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min || value > max)
        return -1;
    *out = value;
    return 0;
}

int state_load(const char *dir, light_state_t *state)
{
    char path[PATH_MAX];
    light_state_t loaded;
    unsigned seen = 0;
    struct stat st;
    char *line = NULL;
    size_t line_cap = 0;
    FILE *file;
    int fd;
    int result = -1;

    if (!state)
        return -1;
    state_init(&loaded);

    if (snprintf(path, sizeof(path), "%s/%s", dir, STATE_FILE) >= (int)sizeof(path))
        return -1;

    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > STATE_MAX_BYTES) {
        close(fd);
        return -1;
    }
    file = fdopen(fd, "r");
    if (!file) {
        close(fd);
        return -1;
    }

    while (getline(&line, &line_cap, file) != -1) {
        char *newline = strpbrk(line, "\r\n");
        char *equals;
        long value;

        if (newline)
            *newline = '\0';
        if (line[0] == '\0')
            continue;
        equals = strchr(line, '=');
        if (!equals)
            goto done;
        *equals = '\0';
        const char *key = line;
        const char *val = equals + 1;

        if (strcmp(key, "version") == 0) {
            if (parse_int(val, STATE_VERSION, STATE_VERSION, &value) != 0)
                goto done;
            seen |= 1u << 0;
        } else if (strcmp(key, "mode") == 0) {
            if (state_parse_mode(val, &loaded.mode) != 0)
                goto done;
            seen |= 1u << 1;
        } else if (strcmp(key, "brightness") == 0) {
            if (parse_int(val, -1, 100, &value) != 0)
                goto done;
            loaded.brightness = (int)value;
            seen |= 1u << 2;
        } else if (strcmp(key, "last_nonzero") == 0) {
            if (parse_int(val, 1, 100, &value) != 0)
                goto done;
            loaded.last_nonzero = (int)value;
            seen |= 1u << 3;
        } else if (strcmp(key, "zones") == 0) {
            if (parse_int(val, 0, 255, &value) != 0)
                goto done;
            loaded.zone_count = (int)value;
            seen |= 1u << 4;
        } else if (strcmp(key, "platform") == 0) {
            char *end = NULL;
            errno = 0;
            value = strtol(val, &end, 16);
            if (errno != 0 || end == val || *end != '\0' || value < 0 ||
                value > 0xFFFF)
                goto done;
            loaded.platform_id = (uint16_t)value;
            seen |= 1u << 5;
        } else {
            goto done;
        }
    }

    if (seen != 0x3F || !state_valid(&loaded))
        goto done;

    *state = loaded;
    result = 0;

done:
    free(line);
    fclose(file);
    return result;
}

int state_save(const char *dir, const light_state_t *state)
{
    char path[PATH_MAX];
    char temp[PATH_MAX];
    int fd;
    int result = -1;

    if (!state_valid(state) || state_ensure_dir(dir) != 0)
        return -1;
    if (snprintf(path, sizeof(path), "%s/%s", dir, STATE_FILE) >= (int)sizeof(path))
        return -1;
    if (snprintf(temp, sizeof(temp), "%s/.state.XXXXXX", dir) >= (int)sizeof(temp))
        return -1;

    fd = mkstemp(temp);
    if (fd < 0)
        return -1;

    if (dprintf(fd,
                "version=%d\n"
                "mode=%s\n"
                "brightness=%d\n"
                "last_nonzero=%d\n"
                "zones=%d\n"
                "platform=%04x\n",
                STATE_VERSION, state_mode_name(state->mode), state->brightness,
                state->last_nonzero, state->zone_count, state->platform_id) < 0)
        goto fail;
    if (fchmod(fd, 0600) != 0)
        goto fail;
    if (fsync(fd) != 0)
        goto fail;
    if (close(fd) != 0) {
        fd = -1;
        goto fail;
    }
    fd = -1;
    if (rename(temp, path) != 0)
        goto fail;

    result = 0;
    goto done;

fail:
    if (fd >= 0)
        close(fd);
    unlink(temp);
done:
    return result;
}
