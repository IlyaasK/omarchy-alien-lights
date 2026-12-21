/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "awelc.h"
#include "state.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { EXIT_OK = 0, EXIT_ERROR = 1, EXIT_USAGE = 2 };

static const char *prog = "alien-lights-ctl";

static void usage(FILE *out)
{
    fprintf(out,
            "Usage: %s [--json] <command>\n"
            "\n"
            "Commands:\n"
            "  off           turn all chassis lighting off\n"
            "  on            turn all chassis lighting to 100%%\n"
            "  dim <0-100>   set brightness\n"
            "  toggle        toggle between off and the last non-zero level\n"
            "  status        show controller presence and last commanded state\n",
            prog);
}

static int resolve_state_dir(char *buf, size_t len)
{
    const char *xdg = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");

    if (xdg && xdg[0] == '/')
        return snprintf(buf, len, "%s/alien-lights", xdg) < (int)len ? 0 : -1;
    if (!home || home[0] != '/')
        return -1;
    return snprintf(buf, len, "%s/.local/state/alien-lights", home) < (int)len
               ? 0
               : -1;
}

static void json_string(const char *text)
{
    fputc('"', stdout);
    if (!text) {
        fputc('"', stdout);
        return;
    }
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p == '"' || *p == '\\')
            fprintf(stdout, "\\%c", *p);
        else if (*p == '\n')
            fputs("\\n", stdout);
        else if (*p == '\r')
            fputs("\\r", stdout);
        else if (*p == '\t')
            fputs("\\t", stdout);
        else if (*p < 0x20)
            fprintf(stdout, "\\u%04x", *p);
        else
            fputc(*p, stdout);
    }
    fputc('"', stdout);
}

static void emit_result(int json, int brightness, int ok, int present,
                        const char *error)
{
    if (!json) {
        if (!ok) {
            fprintf(stderr, "%s: %s\n", prog,
                    error && error[0] ? error : "failed");
            return;
        }
        printf("%s: ", prog);
        if (brightness < 0)
            printf("unknown");
        else if (brightness == 0)
            printf("off");
        else
            printf("%d%%", brightness);
        if (!present)
            printf(" (controller not found)");
        printf("\n");
        return;
    }
    printf("{\"ok\":%s,\"present\":%s,\"brightness\":%d", ok ? "true" : "false",
           present ? "true" : "false", brightness);
    if (!ok && error) {
        fputs(",\"error\":", stdout);
        json_string(error);
    }
    fputs("}\n", stdout);
}

static int64_t wait_seconds(int64_t wait_ms)
{
    if (wait_ms <= 0)
        return 1;
    if (wait_ms > INT64_MAX - 999)
        return wait_ms / 1000;
    return (wait_ms + 999) / 1000;
}

static int run_status(int json, const char *state_dir)
{
    light_state_t state;
    char boot_id[STATE_BOOT_ID_MAX + 1];
    char err[256] = {0};
    int64_t now_ms = 0;

    state_init(&state);
    if (state_now_ms(&now_ms) == 0 &&
        state_boot_id(boot_id, sizeof(boot_id)) == 0)
        (void)state_load(state_dir, now_ms, boot_id, &state);
    awelc_result_t result = awelc_probe(err, sizeof(err));
    int present = result != AWELC_NOT_FOUND;
    if (result != AWELC_OK && result != AWELC_NOT_FOUND) {
        emit_result(json, state_brightness(&state), 0, present, err);
        return EXIT_ERROR;
    }
    emit_result(json, state_brightness(&state), 1, present, NULL);
    return EXIT_OK;
}

static int run_command(int json, const char *state_dir,
                       light_command_t command, int value)
{
    light_state_t state;
    char boot_id[STATE_BOOT_ID_MAX + 1];
    char err[512] = {0};
    int64_t now_ms = 0;
    int target;
    int lock_fd = state_lock(state_dir);

    state_init(&state);
    if (lock_fd < 0) {
        snprintf(err, sizeof(err), "cannot lock state directory: %s",
                 strerror(errno));
        emit_result(json, -1, 0, 1, err);
        return EXIT_ERROR;
    }
    if (state_now_ms(&now_ms) != 0 ||
        state_boot_id(boot_id, sizeof(boot_id)) != 0) {
        emit_result(json, -1, 0, 1, "cannot read monotonic clock");
        close(lock_fd);
        return EXIT_ERROR;
    }

    switch (state_load(state_dir, now_ms, boot_id, &state)) {
    case STATE_OK:
    case STATE_MISSING:
    case STATE_NEW_BOOT:
        break;
    case STATE_CORRUPT:
        state_init(&state);
        state_rate_reset(&state, now_ms);
        if (state_save(state_dir, &state, boot_id) != 0) {
            snprintf(err, sizeof(err), "cannot save state: %s",
                     strerror(errno));
        } else {
            snprintf(err, sizeof(err), "state reset; try again in %llds",
                     (long long)wait_seconds(STATE_RATE_INTERVAL_MS));
        }
        emit_result(json, -1, 0, 1, err);
        close(lock_fd);
        return EXIT_ERROR;
    case STATE_UNSAFE:
        snprintf(err, sizeof(err), "cannot read state: %s", strerror(errno));
        emit_result(json, -1, 0, 1, err);
        close(lock_fd);
        return EXIT_ERROR;
    }

    if (state_target(&state, command, value, &target) != 0) {
        emit_result(json, state_brightness(&state), 0, 1,
                    "invalid command for state");
        close(lock_fd);
        return EXIT_USAGE;
    }

    int64_t retry_ms = state_rate_retry_ms(&state, now_ms);
    if (retry_ms > 0) {
        snprintf(err, sizeof(err), "rate limit exceeded; try again in %llds",
                 (long long)wait_seconds(retry_ms));
        emit_result(json, state_brightness(&state), 0, 1, err);
        close(lock_fd);
        return EXIT_ERROR;
    }

    /* Persist the consumed write slot before opening USB (fail closed). */
    state_rate_consume(&state, now_ms);
    if (state_save(state_dir, &state, boot_id) != 0) {
        snprintf(err, sizeof(err), "cannot save state: %s", strerror(errno));
        emit_result(json, state_brightness(&state), 0, 1, err);
        close(lock_fd);
        return EXIT_ERROR;
    }

    awelc_result_t result = awelc_set_brightness(target, err, sizeof(err));
    int present = result != AWELC_NOT_FOUND;
    if (result == AWELC_NOT_FOUND || result == AWELC_ACCESS ||
        result == AWELC_ERROR) {
        emit_result(json, state_brightness(&state), 0, present, err);
        close(lock_fd);
        return EXIT_ERROR;
    }

    if (result == AWELC_WRITE_FAILED_OFF || result == AWELC_WRITE_UNKNOWN) {
        int64_t done_ms = now_ms;
        (void)state_now_ms(&done_ms);
        state_rate_backoff(&state, done_ms);
    }

    int achieved = result == AWELC_OK                ? target
                   : result == AWELC_WRITE_FAILED_OFF ? 0
                                                      : -1;
    state_update(&state, achieved);
    int saved = state_save(state_dir, &state, boot_id) == 0;
    int ok = result == AWELC_OK && saved;
    if (!ok) {
        if (result == AWELC_OK)
            snprintf(err, sizeof(err),
                     "lighting changed, but state could not be saved");
        else if (!saved) {
            size_t used = strlen(err);
            snprintf(err + used, sizeof(err) - used,
                     "; state could not be saved");
        }
    }
    emit_result(json, state_brightness(&state), ok, present, ok ? NULL : err);
    close(lock_fd);
    return ok ? EXIT_OK : EXIT_ERROR;
}

int main(int argc, char **argv)
{
    char state_dir[PATH_MAX];
    int json = 0;
    int i = 1;

    for (; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0)
            json = 1;
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout);
            return EXIT_OK;
        } else if (argv[i][0] == '-') {
            usage(stderr);
            return EXIT_USAGE;
        } else {
            break;
        }
    }
    const char *command = i < argc ? argv[i++] : NULL;
    int remaining = argc - i;
    if (!command ||
        (strcmp(command, "status") == 0 && remaining != 0) ||
        (strcmp(command, "off") == 0 && remaining != 0) ||
        (strcmp(command, "on") == 0 && remaining != 0) ||
        (strcmp(command, "toggle") == 0 && remaining != 0) ||
        (strcmp(command, "dim") == 0 && remaining != 1)) {
        usage(stderr);
        return EXIT_USAGE;
    }
    light_command_t kind = LIGHT_OFF;
    int value = 0;
    if (strcmp(command, "status") == 0) {
        if (resolve_state_dir(state_dir, sizeof(state_dir)) != 0) {
            fprintf(stderr, "%s: invalid state directory\n", prog);
            return EXIT_ERROR;
        }
        return run_status(json, state_dir);
    } else if (strcmp(command, "on") == 0) {
        kind = LIGHT_ON;
    } else if (strcmp(command, "toggle") == 0) {
        kind = LIGHT_TOGGLE;
    } else if (strcmp(command, "dim") == 0) {
        char *end;
        errno = 0;
        long parsed = strtol(argv[i], &end, 10);
        if (errno != 0 || end == argv[i] || *end != '\0' || parsed < 0 ||
            parsed > 100) {
            fprintf(stderr, "%s: dim needs a brightness between 0 and 100\n",
                    prog);
            return EXIT_USAGE;
        }
        kind = LIGHT_DIM;
        value = (int)parsed;
    } else if (strcmp(command, "off") != 0) {
        usage(stderr);
        return EXIT_USAGE;
    }
    if (resolve_state_dir(state_dir, sizeof(state_dir)) != 0) {
        fprintf(stderr, "%s: invalid state directory\n", prog);
        return EXIT_ERROR;
    }
    return run_command(json, state_dir, kind, value);
}
