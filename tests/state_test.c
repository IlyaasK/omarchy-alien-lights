/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "state.h"

#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static int restore(int value)
{
    if (value < 0)
        return -value;
    if (value > 0)
        return value;
    return 100;
}

static int write_raw(const char *path, const void *data, size_t len, mode_t mode)
{
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0)
        return -1;
    if (fchmod(fd, mode) != 0) {
        close(fd);
        return -1;
    }
    ssize_t n = len > 0 ? write(fd, data, len) : 0;
    close(fd);
    return n == (ssize_t)len ? 0 : -1;
}

static int test_light_states(void)
{
    for (int value = -100; value <= 100; value++) {
        light_state_t state = {value, 0};
        int target = 12345;
        int expected = value > 0 ? value : (value < 0 ? 0 : -1);

        CHECK(state_brightness(&state) == expected);
        CHECK(state_target(&state, LIGHT_OFF, 0, &target) == 0);
        CHECK(target == 0);
        CHECK(state_target(&state, LIGHT_ON, 0, &target) == 0);
        CHECK(target == 100);
        CHECK(state_target(&state, LIGHT_TOGGLE, 0, &target) == 0);
        CHECK(target == (value > 0 ? 0 : restore(value)));

        for (int p = 0; p <= 100; p++) {
            CHECK(state_target(&state, LIGHT_DIM, p, &target) == 0);
            CHECK(target == p);

            light_state_t next = state;
            state_update(&next, p);
            CHECK(next.value == (p == 0 ? -restore(value) : p));

            next = state;
            state_update(&next, -1);
            CHECK(next.value == 0);

            next = state;
            state_update(&next, 0);
            CHECK(next.value == -restore(value));

            next = state;
            state_update(&next, 101);
            state_update(&next, -2);
            CHECK(next.value == value);
        }

        CHECK(state_target(&state, LIGHT_DIM, -1, &target) != 0);
        CHECK(state_target(&state, LIGHT_DIM, 101, &target) != 0);
        CHECK(state_target(&state, LIGHT_OFF, 0, NULL) != 0);
    }

    light_state_t invalid = {101, 0};
    CHECK(state_target(&invalid, LIGHT_OFF, 0, &invalid.value) != 0);
    invalid.value = -101;
    CHECK(state_target(&invalid, LIGHT_OFF, 0, &invalid.value) != 0);
    return 0;
}

static int test_rate_limit(void)
{
    /* Burst and refill at both t=0 (underflow boundary) and t=1000000. */
    const int64_t bases[] = {0, 1000000};
    for (size_t b = 0; b < sizeof(bases) / sizeof(bases[0]); b++) {
        int64_t now = bases[b];
        light_state_t st;
        state_init(&st);
        CHECK(state_rate_valid(&st, now));
        for (int i = 0; i < STATE_RATE_BURST; i++) {
            CHECK(state_rate_retry_ms(&st, now) == 0);
            state_rate_consume(&st, now);
            CHECK(state_rate_valid(&st, now));
        }
        CHECK(state_rate_retry_ms(&st, now) == STATE_RATE_INTERVAL_MS);
        CHECK(state_rate_retry_ms(&st, now + STATE_RATE_INTERVAL_MS - 1) == 1);
        CHECK(state_rate_retry_ms(&st, now + STATE_RATE_INTERVAL_MS) == 0);
        state_rate_consume(&st, now + STATE_RATE_INTERVAL_MS);
        CHECK(state_rate_retry_ms(&st, now + STATE_RATE_INTERVAL_MS) ==
              STATE_RATE_INTERVAL_MS);
    }

    /* Sustained traffic over 1000 s (attempt every 100 ms): strictly capped. */
    light_state_t sustained;
    state_init(&sustained);
    int allowed = 0;
    for (int64_t t = 0; t <= 1000000; t += 100) {
        if (state_rate_retry_ms(&sustained, t) == 0) {
            state_rate_consume(&sustained, t);
            allowed++;
        }
    }
    CHECK(allowed == STATE_RATE_BURST + 1000000 / STATE_RATE_INTERVAL_MS);

    /* Hardware failure backoff drains burst and blocks for BACKOFF_MS. */
    light_state_t failed;
    state_init(&failed);
    state_rate_consume(&failed, 5000);
    state_rate_backoff(&failed, 5100);
    CHECK(state_rate_valid(&failed, 5100));
    CHECK(state_rate_retry_ms(&failed, 5100) == STATE_RATE_BACKOFF_MS);
    CHECK(state_rate_retry_ms(&failed, 5100 + STATE_RATE_BACKOFF_MS - 1) == 1);
    CHECK(state_rate_retry_ms(&failed, 5100 + STATE_RATE_BACKOFF_MS) == 0);
    state_rate_consume(&failed, 5100 + STATE_RATE_BACKOFF_MS);
    CHECK(state_rate_retry_ms(&failed, 5100 + STATE_RATE_BACKOFF_MS) ==
          STATE_RATE_INTERVAL_MS);

    /* Corrupt-state reset cooldown and INT64_MAX overflow safety. */
    light_state_t st;
    state_init(&st);
    state_rate_reset(&st, 9000);
    CHECK(state_rate_valid(&st, 9000));
    CHECK(state_rate_retry_ms(&st, 9000) == STATE_RATE_INTERVAL_MS);
    CHECK(state_rate_retry_ms(&st, 9000 + STATE_RATE_INTERVAL_MS) == 0);

    light_state_t bad = {0, -1};
    CHECK(!state_rate_valid(&bad, 0));
    bad.tat_ms = 0;
    CHECK(!state_rate_valid(&bad, -1));
    light_state_t near_max = {0, INT64_MAX - 10};
    state_rate_consume(&near_max, INT64_MAX - 10);
    CHECK(near_max.tat_ms == INT64_MAX);
    state_rate_backoff(&near_max, INT64_MAX - 10);
    CHECK(near_max.tat_ms == INT64_MAX);
    state_rate_reset(&near_max, INT64_MAX - 10);
    CHECK(near_max.tat_ms == INT64_MAX);

    /* Real OS clock & boot_id checks. */
    int64_t t1 = -1, t2 = -1;
    char boot[STATE_BOOT_ID_MAX + 1] = {0};
    CHECK(state_now_ms(NULL) != 0);
    CHECK(state_now_ms(&t1) == 0 && t1 >= 0);
    CHECK(state_now_ms(&t2) == 0 && t2 >= t1);
    CHECK(state_boot_id(NULL, sizeof(boot)) != 0);
    CHECK(state_boot_id(boot, 4) != 0);
    CHECK(state_boot_id(boot, sizeof(boot)) == 0 && boot[0] != '\0');

    /* Persisted load/save: boot change, future tat_ms, corrupt, unsafe. */
    char tmpl[] = "/tmp/alien-lights-state-test.XXXXXX";
    char *dir = mkdtemp(tmpl);
    char path[PATH_MAX];
    CHECK(dir != NULL && chmod(dir, 0700) == 0);
    CHECK(snprintf(path, sizeof(path), "%s/state", dir) < (int)sizeof(path));

    CHECK(state_load(dir, 10000, "boot-a", &st) == STATE_MISSING);
    st.value = -25;
    st.tat_ms = 12000;
    CHECK(state_save(dir, &st, "boot-a") == 0);
    CHECK(state_load(dir, 10000, "boot-a", &st) == STATE_OK);
    CHECK(st.value == -25 && st.tat_ms == 12000);

    /* Reboot keeps last commanded level and resets write budget. */
    CHECK(state_load(dir, 50, "boot-b", &st) == STATE_NEW_BOOT);
    CHECK(st.value == -25 && st.tat_ms == 0);

    /* Impossible future tat_ms on same boot is rejected as corrupt. */
    CHECK(write_raw(path, "state=25\nboot=boot-a\ntat_ms=999999999999\n", 41,
                    0600) == 0);
    CHECK(state_load(dir, 10000, "boot-a", &st) == STATE_CORRUPT);

    /* Unsafe permissions (0644) and symlinks fail as STATE_UNSAFE. */
    CHECK(write_raw(path, "state=25\nboot=boot-a\ntat_ms=0\n", 30, 0644) == 0);
    CHECK(state_load(dir, 10000, "boot-a", &st) == STATE_UNSAFE);

    char other[PATH_MAX];
    CHECK(snprintf(other, sizeof(other), "%s/other", dir) < (int)sizeof(other));
    CHECK(write_raw(other, "state=25\nboot=boot-a\ntat_ms=0\n", 30, 0600) == 0);
    unlink(path);
    CHECK(symlink(other, path) == 0);
    CHECK(state_load(dir, 10000, "boot-a", &st) == STATE_UNSAFE);
    unlink(path);
    unlink(other);
    rmdir(dir);
    return 0;
}

int main(void)
{
    if (test_light_states() != 0)
        return 1;
    if (test_rate_limit() != 0)
        return 1;
    printf("state test: %d checks passed\n", checks);
    return 0;
}
