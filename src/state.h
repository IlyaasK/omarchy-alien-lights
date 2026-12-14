/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef STATE_H
#define STATE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Explicit lighting state machine.
 *
 * The controller cannot report its current brightness, so the helper keeps
 * the last state it successfully commanded in memory and on disk. Every
 * command is validated against this table before a single USB report is
 * sent; nothing changes the cache unless the controller acknowledged it.
 */
typedef enum {
    LIGHT_UNKNOWN = 0,
    LIGHT_OFF,
    LIGHT_ON,
    LIGHT_DIM
} light_mode_t;

typedef struct {
    light_mode_t mode;
    int brightness;   /* -1 when unknown, otherwise 0..100 */
    int last_nonzero; /* 1..100, used to restore after toggle */
    int zone_count;   /* 0 when unknown, otherwise 1..255 */
    uint16_t platform_id;
} light_state_t;

typedef enum {
    LIGHT_CMD_OFF = 0,
    LIGHT_CMD_ON,
    LIGHT_CMD_DIM,
    LIGHT_CMD_TOGGLE
} light_command_t;

void state_init(light_state_t *state);
int state_valid(const light_state_t *state);

/*
 * Pure transition function. Returns 0 and fills `out` on success, -1 when
 * the command or argument is invalid. Callers run the USB side only after
 * this succeeds.
 */
int state_apply(const light_state_t *in, light_command_t command, int value,
                light_state_t *out);

const char *state_mode_name(light_mode_t mode);
int state_parse_mode(const char *name, light_mode_t *mode);

/* Path helpers. `dir` is the per-user state directory. */
int state_ensure_dir(const char *dir);
int state_lock(const char *dir); /* returns a held flock fd, or -1 */
int state_load(const char *dir, light_state_t *state); /* 0 ok, -1 missing/bad */
int state_save(const char *dir, const light_state_t *state);

#endif /* STATE_H */
