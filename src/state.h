/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef STATE_H
#define STATE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Cross-invocation write budget (GCRA / token bucket) to keep sustained writes
 * far below the AW-ELC failure threshold (~80 rapid writes at 5 ms spacing).
 * Allows a 6-write burst, 1 write every 2 s sustained, and a 6 s backoff after
 * any hardware write failure.
 */
#define STATE_RATE_BURST 6
#define STATE_RATE_INTERVAL_MS 2000
#define STATE_RATE_BACKOFF_MS 6000
#define STATE_BOOT_ID_MAX 64

typedef enum {
    LIGHT_OFF = 0,
    LIGHT_ON,
    LIGHT_DIM,
    LIGHT_TOGGLE
} light_command_t;

typedef enum {
    STATE_OK = 0,       /* loaded state and same-boot rate budget */
    STATE_MISSING,      /* no state file yet (unknown level, full budget) */
    STATE_NEW_BOOT,     /* valid state from an earlier boot (full budget) */
    STATE_CORRUPT,      /* malformed file or impossible future timestamp */
    STATE_UNSAFE        /* symlink, non-regular file, wrong owner/mode, I/O */
} state_load_t;

/*
 * One persisted record holds both lighting state and write budget:
 *   value:  0 unknown, 1..100 on, -1..-100 off (-value is toggle restore)
 *   tat_ms: GCRA theoretical arrival time on CLOCK_BOOTTIME (milliseconds)
 */
typedef struct {
    int value;
    int64_t tat_ms;
} light_state_t;

void state_init(light_state_t *state);
int state_brightness(const light_state_t *state);
int state_target(const light_state_t *state, light_command_t command, int value,
                 int *target);
void state_update(light_state_t *state, int brightness);

int state_rate_valid(const light_state_t *state, int64_t now_ms);
int64_t state_rate_retry_ms(const light_state_t *state, int64_t now_ms);
void state_rate_consume(light_state_t *state, int64_t now_ms);
void state_rate_backoff(light_state_t *state, int64_t now_ms);
void state_rate_reset(light_state_t *state, int64_t now_ms);

int state_now_ms(int64_t *out_ms);
int state_boot_id(char *buf, size_t len);

/* state_lock creates/checks the 0700 directory and holds an exclusive flock. */
int state_lock(const char *dir);
state_load_t state_load(const char *dir, int64_t now_ms, const char *boot_id,
                        light_state_t *state);
int state_save(const char *dir, const light_state_t *state,
               const char *boot_id);

#endif /* STATE_H */
