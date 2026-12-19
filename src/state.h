/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef STATE_H
#define STATE_H

#include <stddef.h>

typedef enum {
    LIGHT_OFF = 0,
    LIGHT_ON,
    LIGHT_DIM,
    LIGHT_TOGGLE
} light_command_t;

/*
 * One signed value holds the whole persisted state:
 *
 *     0        unknown
 *     1..100   on at that brightness
 *    -1..-100  off; -value is the brightness toggle restores
 */
typedef struct {
    int value;
} light_state_t;

void state_init(light_state_t *state);
int state_brightness(const light_state_t *state);
int state_target(const light_state_t *state, light_command_t command, int value,
                 int *target);
void state_update(light_state_t *state, int brightness);

/* state_lock creates/checks the directory and holds an exclusive lock. */
int state_lock(const char *dir);
int state_load(const char *dir, light_state_t *state);
int state_save(const char *dir, const light_state_t *state);

#endif /* STATE_H */
