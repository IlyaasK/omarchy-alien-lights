/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "state.h"

#include <stdio.h>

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

int main(void)
{
    for (int value = -100; value <= 100; value++) {
        light_state_t state = {value};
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

    light_state_t invalid = {101};
    CHECK(state_target(&invalid, LIGHT_OFF, 0, &invalid.value) != 0);
    invalid.value = -101;
    CHECK(state_target(&invalid, LIGHT_OFF, 0, &invalid.value) != 0);

    printf("state test: %d checks passed\n", checks);
    return 0;
}
