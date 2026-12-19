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
#include <unistd.h>

#define STATE_FILE "state"
#define STATE_MAX_BYTES 32

void state_init(light_state_t *state)
{
    state->value = 0;
}

static int state_valid(const light_state_t *state)
{
    return state && state->value >= -100 && state->value <= 100;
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

int state_load(const char *dir, light_state_t *state)
{
    char path[PATH_MAX];
    char buf[STATE_MAX_BYTES];
    struct stat st;
    long value;
    char *end;
    ssize_t n;
    int fd;

    if (!state ||
        snprintf(path, sizeof(path), "%s/%s", dir, STATE_FILE) >=
            (int)sizeof(path))
        return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        st.st_size >= STATE_MAX_BYTES) {
        close(fd);
        return -1;
    }
    n = read(fd, buf, (size_t)st.st_size);
    close(fd);
    if (n != st.st_size)
        return -1;
    buf[n] = '\0';

    if (strncmp(buf, "state=", 6) != 0)
        return -1;
    const char *digits = buf + 6;
    if (!((*digits >= '0' && *digits <= '9') ||
          (*digits == '-' && digits[1] >= '0' && digits[1] <= '9')))
        return -1;
    errno = 0;
    value = strtol(digits, &end, 10);
    if (errno != 0 || end == digits || end[0] != '\n' || end[1] != '\0' ||
        value < -100 || value > 100)
        return -1;
    state->value = (int)value;
    return 0;
}

int state_save(const char *dir, const light_state_t *state)
{
    char path[PATH_MAX];
    char temp[PATH_MAX];
    int fd = -1;

    if (!state_valid(state) || ensure_dir(dir) != 0 ||
        snprintf(path, sizeof(path), "%s/%s", dir, STATE_FILE) >=
            (int)sizeof(path) ||
        snprintf(temp, sizeof(temp), "%s/.state.XXXXXX", dir) >=
            (int)sizeof(temp)) {
        return -1;
    }
    fd = mkstemp(temp);
    if (fd < 0)
        return -1;
    if (dprintf(fd, "state=%d\n", state->value) < 0 ||
        fchmod(fd, 0600) != 0 || fsync(fd) != 0) {
        close(fd);
        unlink(temp);
        return -1;
    }
    if (close(fd) != 0) {
        unlink(temp);
        return -1;
    }
    if (rename(temp, path) != 0) {
        unlink(temp);
        return -1;
    }
    return 0;
}
