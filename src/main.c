/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * alien-lights-ctl: fast, explicit state machine for the Alienware AW-ELC
 * chassis lighting controller (Aurora ACT1250).
 */
#include "awelc.h"
#include "state.h"

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VERSION "1.0.0"

enum {
    EXIT_OK = 0,
    EXIT_ERROR = 1,
    EXIT_USAGE = 2,
    EXIT_ACCESS = 3,
    EXIT_DEVICE = 4,
    EXIT_SAVE = 5
};

typedef struct {
    int simulate;
    int json;
    const char *state_dir;
    awelc_timing_t timing;
} options_t;

static const char *prog = "alien-lights-ctl";

static void usage(FILE *out)
{
    fprintf(out,
            "Usage: %s [options] <command>\n"
            "\n"
            "Commands:\n"
            "  off           turn all chassis lighting off\n"
            "  on            turn all chassis lighting to 100%%\n"
            "  dim <0-100>   set brightness\n"
            "  toggle        toggle between off and the last non-zero level\n"
            "  status        show controller and cached lighting state\n"
            "  version       print the helper version\n"
            "\n"
            "Options:\n"
            "  --json             emit one JSON object on stdout\n"
            "  --simulate         do not touch USB; exercise the state machine\n"
            "  --state-dir <dir>  override the state directory\n"
            "  --timeout-ms <n>   acknowledgement timeout (default %d)\n"
            "  --delay-ms <n>     minimum gap before the first read (default %d)\n"
            "  --poll-ms <n>      gap between acknowledgement reads (default %d)\n"
            "  -h, --help         show this help\n"
            "  -V, --version      print the helper version\n",
            prog, AWELC_DEFAULT_TIMEOUT_MS, AWELC_DEFAULT_DELAY_MS,
            AWELC_DEFAULT_POLL_MS);
}

static int parse_long(const char *text, long min, long max, long *out)
{
    char *end = NULL;
    long value;

    if (!text || *text == '\0')
        return -1;
    errno = 0;
    value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min || value > max)
        return -1;
    *out = value;
    return 0;
}

static int resolve_state_dir(const char *override, char *buf, size_t len)
{
    const char *xdg;
    const char *home;

    if (override && override[0] != '\0')
        return snprintf(buf, len, "%s", override) < (int)len ? 0 : -1;

    xdg = getenv("XDG_STATE_HOME");
    if (xdg && xdg[0] == '/')
        return snprintf(buf, len, "%s/alien-lights", xdg) < (int)len ? 0 : -1;

    home = getenv("HOME");
    if (!home || home[0] != '/')
        return -1;
    return snprintf(buf, len, "%s/.local/state/alien-lights", home) < (int)len
               ? 0
               : -1;
}

static void json_string(FILE *out, const char *text)
{
    const unsigned char *p = (const unsigned char *)(text ? text : "");

    fputc('"', out);
    for (; *p; p++) {
        switch (*p) {
        case '"':
            fputs("\\\"", out);
            break;
        case '\\':
            fputs("\\\\", out);
            break;
        case '\b':
            fputs("\\b", out);
            break;
        case '\f':
            fputs("\\f", out);
            break;
        case '\n':
            fputs("\\n", out);
            break;
        case '\r':
            fputs("\\r", out);
            break;
        case '\t':
            fputs("\\t", out);
            break;
        default:
            if (*p < 0x20)
                fprintf(out, "\\u%04x", *p);
            else
                fputc(*p, out);
        }
    }
    fputc('"', out);
}

static void emit_result(const options_t *options, const light_state_t *state,
                        const awelc_info_t *info, int ok, int present,
                        int persisted, const char *error)
{
    if (!options->json) {
        if (!ok)
            fprintf(stderr, "%s: %s\n", prog, error && error[0] ? error : "failed");
        else if (info)
            printf("%s: lights %s at %d%% (%u segments, platform 0x%04x)\n",
                   prog, state_mode_name(state->mode), state->brightness,
                   info->zone_count, info->platform_id);
        else
            printf("%s: lights %s at %d%%\n", prog,
                   state_mode_name(state->mode), state->brightness);
        if (ok && !persisted)
            fprintf(stderr, "%s: warning: could not persist state\n", prog);
        return;
    }

    fputs("{\"ok\":", stdout);
    fputs(ok ? "true" : "false", stdout);
    fputs(",\"present\":", stdout);
    fputs(present ? "true" : "false", stdout);
    fputs(",\"simulated\":", stdout);
    fputs(options->simulate ? "true" : "false", stdout);
    fputs(",\"mode\":", stdout);
    json_string(stdout, state_mode_name(state->mode));
    printf(",\"brightness\":%d", state->brightness);
    printf(",\"last_nonzero\":%d", state->last_nonzero);
    printf(",\"zones\":%d", info ? info->zone_count : state->zone_count);
    if (info) {
        printf(",\"platform\":\"0x%04x\"", info->platform_id);
        fputs(",\"firmware\":", stdout);
        json_string(stdout, info->firmware);
    } else {
        printf(",\"platform\":\"0x%04x\"", state->platform_id);
    }
    fputs(",\"persisted\":", stdout);
    fputs(persisted ? "true" : "false", stdout);
    if (!ok && error) {
        fputs(",\"error\":", stdout);
        json_string(stdout, error);
    }
    fputs("}\n", stdout);
}

static int exit_for_awelc(int result)
{
    switch (result) {
    case AWELC_ERR_NOT_FOUND:
        return EXIT_DEVICE;
    case AWELC_ERR_ACCESS:
        return EXIT_ACCESS;
    case AWELC_ERR_ARGUMENT:
        return EXIT_USAGE;
    case AWELC_ERR_USB:
    case AWELC_ERR_PROTOCOL:
    default:
        return EXIT_DEVICE;
    }
}

static int simulate_info(awelc_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->platform_id = 0x0811;
    info->zone_count = 70;
    snprintf(info->firmware, sizeof(info->firmware), "simulated");
    return AWELC_OK;
}

int main(int argc, char **argv)
{
    static const struct option long_options[] = {
        {"json", no_argument, NULL, 'j'},
        {"simulate", no_argument, NULL, 's'},
        {"state-dir", required_argument, NULL, 'd'},
        {"timeout-ms", required_argument, NULL, 't'},
        {"delay-ms", required_argument, NULL, 'D'},
        {"poll-ms", required_argument, NULL, 'p'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, 'V'},
        {NULL, 0, NULL, 0}};
    options_t options = {0};
    char state_dir[PATH_MAX];
    light_state_t state;
    char err[512] = {0};
    int lock_fd = -1;
    int status;

    options.timing.timeout_ms = AWELC_DEFAULT_TIMEOUT_MS;
    options.timing.delay_ms = AWELC_DEFAULT_DELAY_MS;
    options.timing.poll_ms = AWELC_DEFAULT_POLL_MS;

    for (;;) {
        int index = 0;
        int c = getopt_long(argc, argv, "hV", long_options, &index);
        long value;

        if (c == -1)
            break;
        switch (c) {
        case 'j':
            options.json = 1;
            break;
        case 's':
            options.simulate = 1;
            break;
        case 'd':
            options.state_dir = optarg;
            break;
        case 't':
            if (parse_long(optarg, 10, 60000, &value) != 0) {
                fprintf(stderr, "%s: invalid --timeout-ms\n", prog);
                return EXIT_USAGE;
            }
            options.timing.timeout_ms = (int)value;
            break;
        case 'D':
            if (parse_long(optarg, 0, 5000, &value) != 0) {
                fprintf(stderr, "%s: invalid --delay-ms\n", prog);
                return EXIT_USAGE;
            }
            options.timing.delay_ms = (int)value;
            break;
        case 'p':
            if (parse_long(optarg, 1, 1000, &value) != 0) {
                fprintf(stderr, "%s: invalid --poll-ms\n", prog);
                return EXIT_USAGE;
            }
            options.timing.poll_ms = (int)value;
            break;
        case 'V':
            printf("%s %s\n", prog, VERSION);
            return EXIT_OK;
        case 'h':
            usage(stdout);
            return EXIT_OK;
        default:
            usage(stderr);
            return EXIT_USAGE;
        }
    }

    if (optind >= argc) {
        usage(stderr);
        return EXIT_USAGE;
    }
    const char *command = argv[optind];

    if (strcmp(command, "version") == 0) {
        printf("%s %s\n", prog, VERSION);
        return EXIT_OK;
    }

    if (resolve_state_dir(options.state_dir, state_dir, sizeof(state_dir)) != 0) {
        fprintf(stderr, "%s: cannot resolve a state directory\n", prog);
        return EXIT_ERROR;
    }
    state_init(&state);

    lock_fd = state_lock(state_dir);
    if (lock_fd < 0) {
        snprintf(err, sizeof(err), "cannot lock state directory: %s",
                 strerror(errno));
        emit_result(&options, &state, NULL, 0, 0, 0, err);
        return EXIT_ERROR;
    }
    (void)state_load(state_dir, &state);

    if (strcmp(command, "status") == 0) {
        awelc_info_t info;
        int present = 0;

        if (options.simulate) {
            simulate_info(&info);
            present = 1;
        } else {
            awelc_t *dev = awelc_open(&status, err, sizeof(err));
            if (!dev) {
                if (status == AWELC_ERR_NOT_FOUND) {
                    emit_result(&options, &state, NULL, 1, 0, 1, NULL);
                    close(lock_fd);
                    return EXIT_OK;
                }
                emit_result(&options, &state, NULL, 0, 1, 1, err);
                close(lock_fd);
                return exit_for_awelc(status);
            }
            present = 1;
            memset(&info, 0, sizeof(info));
            status = awelc_configuration(dev, &options.timing, &info, err,
                                         sizeof(err));
            if (status == AWELC_OK)
                status = awelc_firmware(dev, &options.timing, info.firmware,
                                        sizeof(info.firmware), err, sizeof(err));
            awelc_close(dev);
            if (status != AWELC_OK) {
                emit_result(&options, &state, NULL, 0, 1, 1, err);
                close(lock_fd);
                return exit_for_awelc(status);
            }
        }

        if (info.zone_count != state.zone_count ||
            info.platform_id != state.platform_id) {
            state.zone_count = info.zone_count;
            state.platform_id = info.platform_id;
            if (!options.simulate)
                state_save(state_dir, &state);
        }
        emit_result(&options, &state, &info, 1, present, 1, NULL);
        close(lock_fd);
        return EXIT_OK;
    }

    light_command_t transition;
    int arg = 0;
    int needs_arg = 0;

    if (strcmp(command, "off") == 0) {
        transition = LIGHT_CMD_OFF;
    } else if (strcmp(command, "on") == 0) {
        transition = LIGHT_CMD_ON;
    } else if (strcmp(command, "toggle") == 0) {
        transition = LIGHT_CMD_TOGGLE;
    } else if (strcmp(command, "dim") == 0) {
        long value;
        if (optind + 1 >= argc ||
            parse_long(argv[optind + 1], 0, 100, &value) != 0) {
            fprintf(stderr, "%s: dim needs a brightness between 0 and 100\n", prog);
            close(lock_fd);
            return EXIT_USAGE;
        }
        transition = LIGHT_CMD_DIM;
        arg = (int)value;
        needs_arg = 1;
    } else {
        fprintf(stderr, "%s: unknown command '%s'\n", prog, command);
        usage(stderr);
        close(lock_fd);
        return EXIT_USAGE;
    }

    if ((!needs_arg && optind + 1 < argc) || (needs_arg && optind + 2 < argc)) {
        fprintf(stderr, "%s: unexpected arguments\n", prog);
        close(lock_fd);
        return EXIT_USAGE;
    }

    light_state_t next;
    if (state_apply(&state, transition, arg, &next) != 0) {
        snprintf(err, sizeof(err), "invalid transition from state '%s'",
                 state_mode_name(state.mode));
        emit_result(&options, &state, NULL, 0, 0, 1, err);
        close(lock_fd);
        return EXIT_ERROR;
    }

    awelc_info_t info;
    int present = 0;
    int persisted = 1;

    if (options.simulate) {
        simulate_info(&info);
        present = 1;
    } else {
        awelc_t *dev = awelc_open(&status, err, sizeof(err));
        if (!dev) {
            emit_result(&options, &state, NULL, 0, status == AWELC_ERR_ACCESS, 1,
                        err);
            close(lock_fd);
            return exit_for_awelc(status);
        }
        present = 1;

        memset(&info, 0, sizeof(info));
        info.zone_count = (uint8_t)next.zone_count;
        info.platform_id = next.platform_id;

        if (info.zone_count == 0) {
            status = awelc_configuration(dev, &options.timing, &info, err,
                                         sizeof(err));
        } else {
            status = AWELC_OK;
        }

        if (status == AWELC_OK) {
            status = awelc_set_brightness(dev, &options.timing, &info,
                                          next.brightness, 1, err, sizeof(err));
            if (status != AWELC_OK) {
                /* A stale cached segment count is the one recoverable case:
                 * re-read the controller and try the command once more. */
                awelc_info_t fresh;
                char ignored[256] = {0};
                memset(&fresh, 0, sizeof(fresh));
                if (awelc_configuration(dev, &options.timing, &fresh, ignored,
                                        sizeof(ignored)) == AWELC_OK &&
                    (fresh.zone_count != info.zone_count ||
                     fresh.platform_id != info.platform_id)) {
                    info = fresh;
                    status = awelc_set_brightness(dev, &options.timing, &info,
                                                  next.brightness, 1, err,
                                                  sizeof(err));
                }
            }
        }
        awelc_close(dev);

        if (status != AWELC_OK) {
            /* The cache must not claim a state the controller refused. */
            emit_result(&options, &state, NULL, 0, present, 1, err);
            close(lock_fd);
            return exit_for_awelc(status);
        }
    }

    next.zone_count = info.zone_count;
    next.platform_id = info.platform_id;
    if (state_save(state_dir, &next) != 0)
        persisted = 0;

    emit_result(&options, &next, &info, 1, present, persisted, NULL);
    close(lock_fd);
    /* The hardware changed even if the cache could not be written; report
     * success and let `persisted: false` carry the warning. */
    return EXIT_OK;
}
