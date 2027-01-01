/* gloriousctl - configure Glorious Model O/D and related SinoWealth mice.
 *
 * Copyright (c) 2020 Marian Beermann and contributors, EUPL v1.2.
 *
 * The protocol is reverse engineered. Field offsets were cross-checked
 * against the SinoWealth driver of libratbag and a V103 configuration dump
 * of a wired Model O (258a:0036).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <getopt.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

#include <hidapi/hidapi.h>

#define GLORIOUSCTL_VERSION "0.2.0"

/* Exit codes. */
#define EXIT_OK 0
#define EXIT_DEVICE 1 /* no device, I/O error, refused write */
#define EXIT_USAGE 2  /* invalid command line */

/* ------------------------------------------------------------------ */
/* Protocol constants                                                   */
/* ------------------------------------------------------------------ */

#define REPORT_ID_CONFIG 0x04
#define REPORT_ID_CMD 0x05
#define REPORT_ID_CONFIG_LONG 0x06 /* G-Wolves Hati and friends; not supported */
#define REPORT_ID_DPI_EVENT 0x07

#define CMD_FIRMWARE 0x01
#define CMD_CONFIG 0x11
#define CMD_DEBOUNCE 0x1a
#define CMD_BATTERY 0x1d /* unconfirmed; see get_battery_status() */

#define CMD_SIZE 6
#define CONFIG_REPORT_SIZE 520 /* size of the feature report on the wire */
#define CONFIG_SIZE_MIN 123    /* shortest known configuration block */
#define CONFIG_SIZE_MAX 167    /* longest known configuration block */
#define DPI_EVENT_SIZE 8

#define NUM_DPIS 6       /* slots exposed by the vendor software */
#define NUM_DPI_SLOTS 8  /* slots present in the configuration block */
#define MAX_EFFECT_COLORS 7

#define DEBOUNCE_MIN 4
#define DEBOUNCE_MAX 16

/* Offsets into the configuration block, including the report ID byte. */
enum config_offset {
    OFF_REPORT_ID = 0,
    OFF_COMMAND = 1,
    OFF_WRITE_LEN = 3,       /* 0 when read, block length - 8 when written */
    OFF_SENSOR = 9,
    OFF_RATE_FLAGS = 10,     /* low nibble polling rate, high nibble flags */
    OFF_DPI_COUNT_ACTIVE = 11, /* low nibble count, high nibble active rank */
    OFF_DPI_DISABLED = 12,   /* bit set: slot disabled */
    OFF_DPI = 13,            /* 16 bytes */
    OFF_DPI_COLOR = 29,      /* 8 x RGB */
    OFF_EFFECT = 53,
    OFF_GLORIOUS_MODE = 54,
    OFF_SINGLE_MODE = 56,
    OFF_SINGLE_COLOR = 57,
    OFF_BREATHING7_MODE = 60,
    OFF_BREATHING7_COUNT = 61,
    OFF_BREATHING7_COLORS = 62, /* 7 colors */
    OFF_TAIL_MODE = 83,
    OFF_BREATHING_MODE = 84,
    OFF_RAVE_MODE = 116,
    OFF_RAVE_COLORS = 117,   /* 2 colors */
    OFF_WAVE_MODE = 124,
    OFF_BREATHING1_MODE = 125,
    OFF_BREATHING1_COLOR = 126,
    OFF_LIFT_OFF = 129,
};

#define FLAG_XY_INDEPENDENT 0x80 /* in OFF_RATE_FLAGS */
#define EFFECT_NOT_SUPPORTED 0xff

enum sensor {
    SENSOR_PMW3360 = 0x06,
    SENSOR_PMW3212 = 0x08,
    SENSOR_PAW3325 = 0x0b,
    SENSOR_PMW3327 = 0x0e,
    SENSOR_PMW3389 = 0x0f,
};

/* ------------------------------------------------------------------ */
/* Supported devices                                                    */
/* ------------------------------------------------------------------ */

enum led_order {
    LED_RBG,  /* effect colors are stored red, blue, green */
    LED_RGB,  /* effect colors are stored red, green, blue */
    LED_NONE, /* no lighting; never touch the effect fields */
};

/* A USB ID is not enough to identify a SinoWealth mouse: 258a:0027 alone is
 * used by several unrelated products. Writing is therefore only enabled for
 * a known combination of USB ID and firmware version.
 */
struct known_device {
    uint16_t vid;
    uint16_t pid;
    const char *firmware;
    const char *name;
    enum led_order led;
    int supported;   /* 0: recognised, but uses a protocol we do not speak */
    int has_battery; /* 1: query battery status in --info */
};

static const struct known_device known_devices[] = {
    { 0x258a, 0x0036, "V103", "Glorious Model O/O-", LED_RBG, 1, 0 },
    { 0x258a, 0x0033, "V102", "Glorious Model D", LED_RBG, 1, 0 },
    { 0x258a, 0x0027, "V102", "Glorious Model O (old firmware)", LED_RBG, 1, 0 },
    { 0x258a, 0x0027, "3106", "Dream Machines DM5 Blink", LED_RGB, 1, 0 },
    /* Shares the USB ID with the DM5 but uses report ID 0x06. */
    { 0x258a, 0x0027, "V161", "G-Wolves Hati", LED_NONE, 0, 0 },
};

#define NUM_KNOWN_DEVICES (sizeof(known_devices) / sizeof(known_devices[0]))

static const struct known_device *find_known_device(uint16_t vid, uint16_t pid, const char *firmware)
{
    for(size_t i = 0; i < NUM_KNOWN_DEVICES; i++) {
        const struct known_device *kd = &known_devices[i];
        if(kd->vid == vid && kd->pid == pid && !strcmp(kd->firmware, firmware)) {
            return kd;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* RGB effects                                                          */
/* ------------------------------------------------------------------ */

struct effect {
    const char *name;  /* command line name */
    const char *label; /* shown by --info */
    uint8_t code;
    uint8_t mode_off;  /* 0: effect has no mode byte */
    int has_brightness;
    int has_speed;
    uint8_t color_off; /* 0: effect has no colors */
    uint8_t min_colors;
    uint8_t max_colors;
    uint8_t count_off; /* 0: no color counter */
};

/* The mode byte holds the speed in the low nibble and the brightness in the
 * high nibble. Which nibbles an effect honours follows the notes of the
 * original author; parameters an effect does not use are rejected.
 */
static const struct effect effects[] = {
    { "off", "Off", 0x0, 0, 0, 0, 0, 0, 0, 0 },
    { "glorious", "Glorious mode", 0x1, OFF_GLORIOUS_MODE, 0, 1, 0, 0, 0, 0 },
    { "single", "Single color", 0x2, OFF_SINGLE_MODE, 1, 0, OFF_SINGLE_COLOR, 1, 1, 0 },
    { "breathing7", "Seven-color breathing", 0x3, OFF_BREATHING7_MODE, 0, 1,
      OFF_BREATHING7_COLORS, 1, 7, OFF_BREATHING7_COUNT },
    { "tail", "Tail effect", 0x4, OFF_TAIL_MODE, 1, 1, 0, 0, 0, 0 },
    { "breathing", "RGB breathing", 0x5, OFF_BREATHING_MODE, 0, 1, 0, 0, 0, 0 },
    { "rave", "Two-color rave", 0x7, OFF_RAVE_MODE, 1, 1, OFF_RAVE_COLORS, 2, 2, 0 },
    { "wave", "Wave effect", 0x9, OFF_WAVE_MODE, 1, 1, 0, 0, 0, 0 },
    { "breathing1", "Single color breathing", 0xa, OFF_BREATHING1_MODE, 0, 1,
      OFF_BREATHING1_COLOR, 1, 1, 0 },
};

#define NUM_EFFECTS (sizeof(effects) / sizeof(effects[0]))

static const struct effect *effect_by_name(const char *name)
{
    for(size_t i = 0; i < NUM_EFFECTS; i++) {
        if(!strcmp(effects[i].name, name)) {
            return &effects[i];
        }
    }
    return NULL;
}

static const struct effect *effect_by_code(uint8_t code)
{
    for(size_t i = 0; i < NUM_EFFECTS; i++) {
        if(effects[i].code == code) {
            return &effects[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Sensor and value conversions                                         */
/* ------------------------------------------------------------------ */

static const char *sensor_name(uint8_t sensor)
{
    switch(sensor) {
    case SENSOR_PMW3360: return "PMW3360";
    case SENSOR_PMW3212: return "PMW3212";
    case SENSOR_PAW3325: return "PAW3325";
    case SENSOR_PMW3327: return "PMW3327";
    case SENSOR_PMW3389: return "PMW3389";
    default: return NULL;
    }
}

/* Returns the highest DPI the sensor accepts, 0 for an unknown sensor. */
static unsigned int sensor_max_dpi(uint8_t sensor)
{
    switch(sensor) {
    case SENSOR_PMW3360: return 12000;
    case SENSOR_PMW3212: return 7200;
    case SENSOR_PAW3325: return 8000;
    case SENSOR_PMW3327: return 10200;
    case SENSOR_PMW3389: return 16000;
    default: return 0;
    }
}

/* PMW3360, PMW3327 and PAW3325 store (DPI / 100) - 1, the others DPI / 100. */
static unsigned int sensor_dpi_bias(uint8_t sensor)
{
    return sensor == SENSOR_PMW3360 || sensor == SENSOR_PMW3327 || sensor == SENSOR_PAW3325;
}

static unsigned int raw_to_dpi(uint8_t sensor, uint8_t raw)
{
    return (raw + sensor_dpi_bias(sensor)) * 100U;
}

static uint8_t dpi_to_raw(uint8_t sensor, unsigned int dpi)
{
    return (uint8_t)(dpi / 100U - sensor_dpi_bias(sensor));
}

static const unsigned int polling_rates[] = { 0, 125, 250, 500, 1000 };
#define NUM_POLLING_RATES (sizeof(polling_rates) / sizeof(polling_rates[0]))

/* Returns the polling rate in Hz, 0 for an unknown raw value. */
static unsigned int raw_to_polling_rate(uint8_t raw)
{
    return raw < NUM_POLLING_RATES ? polling_rates[raw] : 0;
}

/* Returns the raw value, 0 for an unsupported rate. */
static uint8_t polling_rate_to_raw(unsigned int hz)
{
    for(uint8_t i = 1; i < NUM_POLLING_RATES; i++) {
        if(polling_rates[i] == hz) {
            return i;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Command line parsing                                                 */
/* ------------------------------------------------------------------ */

struct request {
    int info, listen, list, help, version;
    int verbose, dry_run, force;
    const char *device;

    int have_dpi;
    int dpi_count;
    unsigned int dpi[NUM_DPIS];

    int have_dpi_color;
    int dpi_color_count;
    uint32_t dpi_color[NUM_DPIS];

    int have_select;
    unsigned int select;

    const struct effect *effect;

    int have_colors;
    int color_count;
    uint32_t colors[MAX_EFFECT_COLORS];

    int have_brightness;
    unsigned int brightness;

    int have_speed;
    unsigned int speed;

    int have_debounce;
    unsigned int debounce;

    int have_rate;
    unsigned int rate;
};

#define TOKEN_SIZE 16

/* Split a comma separated list. Empty elements are an error.
 * Returns the number of tokens or -1.
 */
static int split_list(const char *opt, const char *arg, char tokens[][TOKEN_SIZE], int max_tokens)
{
    int count = 0;
    const char *p = arg;

    for(;;) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);

        if(len == 0) {
            fprintf(stderr, "%s: empty value in list '%s'\n", opt, arg);
            return -1;
        }
        if(len >= TOKEN_SIZE) {
            fprintf(stderr, "%s: value too long in list '%s'\n", opt, arg);
            return -1;
        }
        if(count == max_tokens) {
            fprintf(stderr, "%s: at most %d values are accepted\n", opt, max_tokens);
            return -1;
        }
        memcpy(tokens[count], p, len);
        tokens[count][len] = '\0';
        count++;

        if(!comma) {
            return count;
        }
        p = comma + 1;
    }
}

/* Parse a plain decimal number within [min, max]. Returns 0 or -1. */
static int parse_number(const char *opt, const char *text, unsigned int min, unsigned int max,
                        unsigned int *out)
{
    size_t len = strlen(text);
    unsigned long value = 0;

    if(len == 0 || len > 9 || strspn(text, "0123456789") != len) {
        fprintf(stderr, "%s: '%s' is not a number\n", opt, text);
        return -1;
    }
    value = strtoul(text, NULL, 10);
    if(value < min || value > max) {
        fprintf(stderr, "%s: %s is out of range (%u-%u)\n", opt, text, min, max);
        return -1;
    }
    *out = (unsigned int)value;
    return 0;
}

/* Parse exactly six hex digits as 0xRRGGBB. Returns 0 or -1. */
static int parse_color(const char *opt, const char *text, uint32_t *out)
{
    if(strlen(text) != 6 || strspn(text, "0123456789abcdefABCDEF") != 6) {
        fprintf(stderr, "%s: '%s' is not a color, expected RRGGBB\n", opt, text);
        return -1;
    }
    *out = (uint32_t)strtoul(text, NULL, 16);
    return 0;
}

static int parse_color_list(const char *opt, const char *arg, uint32_t *out, int max, int *count)
{
    char tokens[MAX_EFFECT_COLORS][TOKEN_SIZE];
    int n = split_list(opt, arg, tokens, max);

    if(n < 0) {
        return -1;
    }
    for(int i = 0; i < n; i++) {
        if(parse_color(opt, tokens[i], &out[i])) {
            return -1;
        }
    }
    *count = n;
    return 0;
}

static int parse_dpi_list(const char *opt, const char *arg, struct request *req)
{
    char tokens[NUM_DPIS][TOKEN_SIZE];
    int n = split_list(opt, arg, tokens, NUM_DPIS);

    if(n < 0) {
        return -1;
    }
    for(int i = 0; i < n; i++) {
        /* The upper bound depends on the sensor and is checked later. */
        if(parse_number(opt, tokens[i], 100, 25600, &req->dpi[i])) {
            return -1;
        }
        if(req->dpi[i] % 100 != 0) {
            fprintf(stderr, "%s: %u is not a multiple of 100\n", opt, req->dpi[i]);
            return -1;
        }
    }
    req->dpi_count = n;
    return 0;
}

enum {
    OPT_INFO = 256,
    OPT_HELP,
    OPT_VERSION,
    OPT_LISTEN,
    OPT_LIST,
    OPT_DEVICE,
    OPT_VERBOSE,
    OPT_DRY_RUN,
    OPT_FORCE,
    OPT_SET_DPI,
    OPT_SET_DPI_COLOR,
    OPT_SELECT_DPI,
    OPT_SET_EFFECT,
    OPT_SET_COLORS,
    OPT_SET_BRIGHTNESS,
    OPT_SET_SPEED,
    OPT_SET_DEBOUNCE,
    OPT_SET_RATE,
};

static const struct option long_options[] = {
    { "info", no_argument, 0, OPT_INFO },
    { "help", no_argument, 0, OPT_HELP },
    { "version", no_argument, 0, OPT_VERSION },
    { "listen", no_argument, 0, OPT_LISTEN },
    { "list-devices", no_argument, 0, OPT_LIST },
    { "device", required_argument, 0, OPT_DEVICE },
    { "verbose", no_argument, 0, OPT_VERBOSE },
    { "dry-run", no_argument, 0, OPT_DRY_RUN },
    { "force", no_argument, 0, OPT_FORCE },
    { "set-dpi", required_argument, 0, OPT_SET_DPI },
    { "set-dpi-color", required_argument, 0, OPT_SET_DPI_COLOR },
    { "select-dpi", required_argument, 0, OPT_SELECT_DPI },
    { "set-effect", required_argument, 0, OPT_SET_EFFECT },
    { "set-colors", required_argument, 0, OPT_SET_COLORS },
    { "set-brightness", required_argument, 0, OPT_SET_BRIGHTNESS },
    { "set-speed", required_argument, 0, OPT_SET_SPEED },
    { "set-debounce-time", required_argument, 0, OPT_SET_DEBOUNCE },
    { "set-polling-rate", required_argument, 0, OPT_SET_RATE },
    { 0, 0, 0, 0 },
};

static int wants_config_change(const struct request *req)
{
    return req->have_dpi || req->have_dpi_color || req->have_select || req->effect ||
           req->have_colors || req->have_brightness || req->have_speed || req->have_rate;
}

static int wants_set(const struct request *req)
{
    return wants_config_change(req) || req->have_debounce;
}

/* Returns 0 when the setting was not given before, -1 otherwise. */
static int once(int *seen, const char *opt)
{
    if(*seen) {
        fprintf(stderr, "%s was given more than once\n", opt);
        return -1;
    }
    *seen = 1;
    return 0;
}

/* Fill `req` from the command line. Nothing here talks to a device.
 * Returns 0 or -1.
 */
static int parse_args(int argc, char *argv[], struct request *req)
{
    int have_effect = 0;

    memset(req, 0, sizeof(*req));

    for(;;) {
        int c = getopt_long(argc, argv, "", long_options, NULL);
        if(c == -1) {
            break;
        }
        switch(c) {
        case OPT_INFO: req->info = 1; break;
        case OPT_HELP: req->help = 1; break;
        case OPT_VERSION: req->version = 1; break;
        case OPT_LISTEN: req->listen = 1; break;
        case OPT_LIST: req->list = 1; break;
        case OPT_VERBOSE: req->verbose = 1; break;
        case OPT_DRY_RUN: req->dry_run = 1; break;
        case OPT_FORCE: req->force = 1; break;
        case OPT_DEVICE:
            if(req->device) {
                fprintf(stderr, "--device was given more than once\n");
                return -1;
            }
            req->device = optarg;
            break;
        case OPT_SET_DPI:
            if(once(&req->have_dpi, "--set-dpi") || parse_dpi_list("--set-dpi", optarg, req)) {
                return -1;
            }
            break;
        case OPT_SET_DPI_COLOR:
            if(once(&req->have_dpi_color, "--set-dpi-color") ||
               parse_color_list("--set-dpi-color", optarg, req->dpi_color, NUM_DPIS,
                                &req->dpi_color_count)) {
                return -1;
            }
            break;
        case OPT_SELECT_DPI:
            if(once(&req->have_select, "--select-dpi") ||
               parse_number("--select-dpi", optarg, 1, NUM_DPI_SLOTS, &req->select)) {
                return -1;
            }
            break;
        case OPT_SET_EFFECT:
            if(once(&have_effect, "--set-effect")) {
                return -1;
            }
            req->effect = effect_by_name(optarg);
            if(!req->effect) {
                fprintf(stderr, "--set-effect: unknown effect '%s'\n", optarg);
                return -1;
            }
            break;
        case OPT_SET_COLORS:
            if(once(&req->have_colors, "--set-colors") ||
               parse_color_list("--set-colors", optarg, req->colors, MAX_EFFECT_COLORS,
                                &req->color_count)) {
                return -1;
            }
            break;
        case OPT_SET_BRIGHTNESS:
            if(once(&req->have_brightness, "--set-brightness") ||
               parse_number("--set-brightness", optarg, 0, 4, &req->brightness)) {
                return -1;
            }
            break;
        case OPT_SET_SPEED:
            if(once(&req->have_speed, "--set-speed") ||
               parse_number("--set-speed", optarg, 1, 3, &req->speed)) {
                return -1;
            }
            break;
        case OPT_SET_DEBOUNCE:
            if(once(&req->have_debounce, "--set-debounce-time") ||
               parse_number("--set-debounce-time", optarg, DEBOUNCE_MIN, DEBOUNCE_MAX,
                            &req->debounce)) {
                return -1;
            }
            if(req->debounce % 2 != 0) {
                fprintf(stderr, "--set-debounce-time: %u is not an even number\n", req->debounce);
                return -1;
            }
            break;
        case OPT_SET_RATE:
            if(once(&req->have_rate, "--set-polling-rate") ||
               parse_number("--set-polling-rate", optarg, 125, 1000, &req->rate)) {
                return -1;
            }
            if(!polling_rate_to_raw(req->rate)) {
                fprintf(stderr, "--set-polling-rate: %u is not one of 125, 250, 500, 1000\n",
                        req->rate);
                return -1;
            }
            break;
        default:
            /* getopt_long already printed a message. */
            return -1;
        }
    }

    if(optind < argc) {
        fprintf(stderr, "Unexpected argument '%s'\n", argv[optind]);
        return -1;
    }
    if(req->help || req->version) {
        return 0;
    }

    int modes = req->info + req->listen + req->list + (wants_set(req) ? 1 : 0);
    if(modes == 0) {
        fprintf(stderr, "Nothing to do. See --help.\n");
        return -1;
    }
    if(modes > 1) {
        fprintf(stderr, "--info, --listen, --list-devices and the --set options "
                        "cannot be combined\n");
        return -1;
    }
    if((req->dry_run || req->force) && !wants_set(req)) {
        fprintf(stderr, "--dry-run and --force only apply to the --set options\n");
        return -1;
    }
    return 0;
}

static void print_help(FILE *out)
{
    fprintf(out,
            "gloriousctl " GLORIOUSCTL_VERSION "\n"
            "A utility to adjust the settings of Glorious Model O/D and related mice\n"
            "Copyright (c) 2020 Marian Beermann and contributors, EUPL v1.2\n"
            "\n"
            "Usage:\n"
            " gloriousctl --info\n"
            "\tShow the current configuration of the mouse. Nothing is changed.\n"
            " gloriousctl --list-devices\n"
            "\tList the supported mice that are connected.\n"
            " gloriousctl --listen\n"
            "\tShow DPI changes made with the button on the mouse.\n"
            " gloriousctl [--dry-run] --set-... [--set-...]\n"
            "\tChange settings. They are stored in the mouse.\n"
            " gloriousctl --help | --version\n"
            "\n"
            "Settings:\n"
            " --set-dpi DPI1,...\n"
            "\tConfigure one to six DPI steps, in multiples of 100.\n"
            " --select-dpi N\n"
            "\tMake DPI setting N (as numbered by --info) the active one.\n"
            " --set-dpi-color RRGGBB,...\n"
            "\tSet the indicator color of the first DPI settings.\n"
            " --set-polling-rate 125|250|500|1000\n"
            "\tSet the USB polling rate in Hz.\n"
            " --set-debounce-time 4|6|8|10|12|14|16\n"
            "\tSet the click debounce time in milliseconds.\n"
            " --set-effect NAME\n"
            "\tSelect the RGB effect: off, glorious, single, breathing, breathing1,\n"
            "\tbreathing7, tail, rave, wave.\n"
            " --set-colors RRGGBB,...\n"
            "\tColors of the effect: one for single and breathing1, one to seven\n"
            "\tfor breathing7, two for rave.\n"
            " --set-brightness 0-4\n"
            "\tBrightness of the effect (single, tail, rave, wave).\n"
            " --set-speed 1-3\n"
            "\tSpeed of the effect (all effects except off and single).\n"
            "\n"
            "Colors, brightness and speed apply to the effect given with --set-effect,\n"
            "or to the effect that is currently active. Values that are not given are\n"
            "left as they are.\n"
            "\n"
            "Options:\n"
            " --device PATH\n"
            "\tUse this device. Required when more than one mouse is connected.\n"
            " --dry-run\n"
            "\tShow which bytes would change, but do not write anything.\n"
            " --force\n"
            "\tAllow writing to a mouse with an unknown firmware version.\n"
            " --verbose\n"
            "\tPrint diagnostics and a hex dump of the configuration.\n"
            "\n"
            "Exit status: 0 success, 1 device or I/O error, 2 invalid usage.\n"
            "\n"
            "Known mice (USB ID, firmware):\n");
    for(size_t i = 0; i < NUM_KNOWN_DEVICES; i++) {
        const struct known_device *kd = &known_devices[i];
        fprintf(out, " - %s (%04x:%04x, %s)%s\n", kd->name, kd->vid, kd->pid, kd->firmware,
                kd->supported ? "" : " - not supported");
    }
}

/* ------------------------------------------------------------------ */
/* Output helpers                                                       */
/* ------------------------------------------------------------------ */

static int use_color = 0;

static void print_color(uint8_t r, uint8_t g, uint8_t b)
{
    if(use_color) {
        printf("\033[38;2;%d;%d;%dm#%02X%02X%02X\033[39m", r, g, b, r, g, b);
    } else {
        printf("#%02X%02X%02X", r, g, b);
    }
}

static void hex_dump(FILE *out, const uint8_t *data, size_t len)
{
    for(size_t row = 0; row < len; row += 16) {
        fprintf(out, "  %04zx ", row);
        for(size_t i = row; i < row + 16; i++) {
            if(i < len) {
                fprintf(out, " %02x", data[i]);
            } else {
                fprintf(out, "   ");
            }
        }
        fprintf(out, "  ");
        for(size_t i = row; i < row + 16 && i < len; i++) {
            fputc(data[i] >= 0x20 && data[i] <= 0x7e ? data[i] : '.', out);
        }
        fputc('\n', out);
    }
}

static void print_hid_error(hid_device *handle, const char *operation)
{
    char err[200];
    const wchar_t *werr = hid_error(handle);
    size_t len = werr ? wcstombs(err, werr, sizeof(err) - 1) : (size_t)-1;

    if(len == (size_t)-1) {
        strcpy(err, "unknown error");
    } else {
        err[len] = '\0';
    }
    fprintf(stderr, "%s: %s\n", operation, err);
}

/* ------------------------------------------------------------------ */
/* Device discovery                                                     */
/* ------------------------------------------------------------------ */

#define MAX_CANDIDATES 16

struct candidate {
    char *path;
    uint16_t vid;
    uint16_t pid;
};

static void free_candidates(struct candidate *cands, int count)
{
    for(int i = 0; i < count; i++) {
        free(cands[i].path);
    }
}

/* Collect the configuration interfaces of all connected mice with a known
 * USB ID. Returns the number found or -1.
 */
static int find_candidates(struct candidate *cands, int max)
{
    int count = 0;

    for(size_t k = 0; k < NUM_KNOWN_DEVICES; k++) {
        const struct known_device *kd = &known_devices[k];
        int seen = 0;

        /* Several table entries share a USB ID; enumerate each ID once. */
        for(size_t j = 0; j < k; j++) {
            if(known_devices[j].vid == kd->vid && known_devices[j].pid == kd->pid) {
                seen = 1;
            }
        }
        if(seen) {
            continue;
        }

        struct hid_device_info *list = hid_enumerate(kd->vid, kd->pid);
        for(struct hid_device_info *info = list; info; info = info->next) {
            int duplicate = 0;

            /* The vendor reports live on the keyboard interface. */
            if(info->interface_number != 1 || !info->path) {
                continue;
            }
            /* HIDAPI lists a path once per HID usage collection. */
            for(int i = 0; i < count; i++) {
                if(!strcmp(cands[i].path, info->path)) {
                    duplicate = 1;
                }
            }
            if(duplicate || count == max) {
                continue;
            }
            cands[count].path = strdup(info->path);
            if(!cands[count].path) {
                hid_free_enumeration(list);
                free_candidates(cands, count);
                fprintf(stderr, "Out of memory\n");
                return -1;
            }
            cands[count].vid = kd->vid;
            cands[count].pid = kd->pid;
            count++;
        }
        hid_free_enumeration(list);
    }
    return count;
}

static void print_candidates(FILE *out, const struct candidate *cands, int count)
{
    for(int i = 0; i < count; i++) {
        fprintf(out, "%s\t%04x:%04x", cands[i].path, cands[i].vid, cands[i].pid);
        /* Name every product known to use this USB ID. */
        const char *sep = "\t";
        for(size_t k = 0; k < NUM_KNOWN_DEVICES; k++) {
            if(known_devices[k].vid == cands[i].vid && known_devices[k].pid == cands[i].pid) {
                fprintf(out, "%s%s", sep, known_devices[k].name);
                sep = " / ";
            }
        }
        fputc('\n', out);
    }
}

/* ------------------------------------------------------------------ */
/* HID transactions                                                     */
/* ------------------------------------------------------------------ */

/* Send a six byte command. Returns 0 or -1. */
static int send_command(hid_device *dev, uint8_t command, uint8_t argument, const char *what)
{
    uint8_t buf[CMD_SIZE] = { REPORT_ID_CMD, command, argument };
    int res = hid_send_feature_report(dev, buf, sizeof(buf));

    if(res != (int)sizeof(buf)) {
        print_hid_error(dev, what);
        return -1;
    }
    return 0;
}

/* Send a six byte command and read the six byte reply. Returns 0 or -1. */
static int query_command(hid_device *dev, uint8_t command, uint8_t reply[CMD_SIZE], const char *what)
{
    int res = 0;

    if(send_command(dev, command, 0, what)) {
        return -1;
    }
    memset(reply, 0, CMD_SIZE);
    reply[0] = REPORT_ID_CMD;
    res = hid_get_feature_report(dev, reply, CMD_SIZE);
    if(res != CMD_SIZE) {
        if(res < 0) {
            print_hid_error(dev, what);
        } else {
            fprintf(stderr, "%s: unexpected reply length %d\n", what, res);
        }
        return -1;
    }
    return 0;
}

/* Read the firmware version into `out` as printable text. Returns 0 or -1. */
static int read_firmware_version(hid_device *dev, char out[5])
{
    uint8_t reply[CMD_SIZE];

    if(query_command(dev, CMD_FIRMWARE, reply, "read firmware version")) {
        return -1;
    }
    for(int i = 0; i < 4; i++) {
        uint8_t c = reply[2 + i];
        out[i] = (c >= 0x20 && c <= 0x7e) ? (char)c : '?';
    }
    out[4] = '\0';
    return 0;
}

/* Returns the debounce time in milliseconds or -1. */
static int read_debounce_time(hid_device *dev)
{
    uint8_t reply[CMD_SIZE];

    if(query_command(dev, CMD_DEBOUNCE, reply, "read debounce time")) {
        return -1;
    }
    return reply[2] * 2;
}

/* Read the configuration block into `cfg` (CONFIG_REPORT_SIZE bytes).
 * Only a block of a known length that carries the expected report ID and
 * command echo is accepted. Returns the block length or -1.
 */
static int read_config(hid_device *dev, uint8_t *cfg)
{
    int res = 0;

    if(send_command(dev, CMD_CONFIG, 0, "request configuration")) {
        return -1;
    }
    memset(cfg, 0, CONFIG_REPORT_SIZE);
    cfg[OFF_REPORT_ID] = REPORT_ID_CONFIG;
    res = hid_get_feature_report(dev, cfg, CONFIG_REPORT_SIZE);
    if(res < 0) {
        print_hid_error(dev, "read configuration");
        return -1;
    }
    if(res < CONFIG_SIZE_MIN || res > CONFIG_SIZE_MAX) {
        fprintf(stderr, "Unexpected configuration length %d (expected %d-%d). "
                        "This mouse is not supported.\n",
                res, CONFIG_SIZE_MIN, CONFIG_SIZE_MAX);
        return -1;
    }
    if(cfg[OFF_REPORT_ID] != REPORT_ID_CONFIG || cfg[OFF_COMMAND] != CMD_CONFIG) {
        fprintf(stderr, "Unexpected configuration header %02x %02x (expected %02x %02x). "
                        "This mouse is not supported.\n",
                cfg[OFF_REPORT_ID], cfg[OFF_COMMAND], REPORT_ID_CONFIG, CMD_CONFIG);
        return -1;
    }
    return res;
}

/* Write the configuration block. Returns 0 or -1. */
static int write_config(hid_device *dev, uint8_t *cfg, int len)
{
    int res = 0;

    cfg[OFF_REPORT_ID] = REPORT_ID_CONFIG;
    cfg[OFF_COMMAND] = CMD_CONFIG;
    cfg[OFF_WRITE_LEN] = (uint8_t)(len - 8);

    res = hid_send_feature_report(dev, cfg, CONFIG_REPORT_SIZE);
    if(res < 0) {
        print_hid_error(dev, "write configuration");
        return -1;
    }
    if(res != CONFIG_REPORT_SIZE) {
        fprintf(stderr, "write configuration: only %d of %d bytes were transferred; "
                        "check the result with --info\n",
                res, CONFIG_REPORT_SIZE);
        return -1;
    }
    return 0;
}

/* Battery status of wireless variants.
 *
 * The command was never confirmed on real hardware and the wireless models
 * use other USB IDs and another interface. It is only sent to devices whose
 * table entry sets has_battery, which is none at the moment.
 */
struct battery_info {
    uint8_t level;       /* 0-100 % */
    uint8_t charging;    /* 0 = not charging, 1 = charging */
    uint16_t voltage_mv; /* millivolts */
};

static int get_battery_status(hid_device *dev, struct battery_info *info)
{
    uint8_t reply[CMD_SIZE];

    if(query_command(dev, CMD_BATTERY, reply, "read battery status")) {
        return -1;
    }
    if(reply[1] != CMD_BATTERY || reply[2] > 100) {
        return -1;
    }
    info->level = reply[2];
    info->charging = reply[3] & 0x01;
    info->voltage_mv = (uint16_t)(reply[4] | (reply[5] << 8));
    return 0;
}

/* ------------------------------------------------------------------ */
/* Configuration block accessors                                        */
/* ------------------------------------------------------------------ */

/* True when `size` bytes at `off` lie within a block of `len` bytes. */
static int has_field(int len, int off, int size)
{
    return off + size <= len;
}

static int is_xy_independent(const uint8_t *cfg)
{
    return (cfg[OFF_RATE_FLAGS] & FLAG_XY_INDEPENDENT) != 0;
}

static unsigned int get_dpi_count(const uint8_t *cfg)
{
    return cfg[OFF_DPI_COUNT_ACTIVE] & 0x0f;
}

/* One-based rank of the active setting among the enabled slots. */
static unsigned int get_active_rank(const uint8_t *cfg)
{
    return cfg[OFF_DPI_COUNT_ACTIVE] >> 4;
}

static void set_dpi_count_active(uint8_t *cfg, unsigned int count, unsigned int rank)
{
    cfg[OFF_DPI_COUNT_ACTIVE] = (uint8_t)((rank << 4) | (count & 0x0f));
}

static int slot_enabled(const uint8_t *cfg, unsigned int slot)
{
    return !(cfg[OFF_DPI_DISABLED] & (1U << slot));
}

/* Effect colors are stored in a device specific order. */
static void get_effect_color(const uint8_t *p, enum led_order order, uint8_t rgb[3])
{
    rgb[0] = p[0];
    rgb[1] = order == LED_RGB ? p[1] : p[2];
    rgb[2] = order == LED_RGB ? p[2] : p[1];
}

static void set_effect_color(uint8_t *p, enum led_order order, uint32_t color)
{
    uint8_t r = (uint8_t)(color >> 16), g = (uint8_t)(color >> 8), b = (uint8_t)color;

    p[0] = r;
    p[1] = order == LED_RGB ? g : b;
    p[2] = order == LED_RGB ? b : g;
}

/* ------------------------------------------------------------------ */
/* Showing the configuration                                            */
/* ------------------------------------------------------------------ */

static void print_effect(const uint8_t *cfg, int len, enum led_order order)
{
    uint8_t code = cfg[OFF_EFFECT];
    const struct effect *fx = effect_by_code(code);

    if(code == EFFECT_NOT_SUPPORTED) {
        printf("RGB effect:         not supported by this mouse\n");
        return;
    }
    if(!fx) {
        printf("RGB effect:         unknown (0x%02x)\n", code);
        return;
    }
    printf("RGB effect:         %s\n", fx->label);

    if(fx->mode_off && has_field(len, fx->mode_off, 1)) {
        uint8_t mode = cfg[fx->mode_off];
        if(fx->has_brightness) {
            printf("  Brightness:       %d\n", mode >> 4);
        }
        if(fx->has_speed) {
            printf("  Speed:            %d\n", mode & 0x0f);
        }
    }
    if(fx->color_off) {
        unsigned int count = fx->max_colors;

        if(fx->count_off && cfg[fx->count_off] < count) {
            count = cfg[fx->count_off];
        }
        if(!has_field(len, fx->color_off, (int)count * 3)) {
            return;
        }
        printf("  Colors:          ");
        for(unsigned int i = 0; i < count; i++) {
            uint8_t rgb[3];
            get_effect_color(cfg + fx->color_off + i * 3, order, rgb);
            printf(" ");
            print_color(rgb[0], rgb[1], rgb[2]);
        }
        printf("\n");
    }
}

static void print_dpi_settings(const uint8_t *cfg)
{
    uint8_t sensor = cfg[OFF_SENSOR];
    int xy = is_xy_independent(cfg);
    unsigned int rank = 0;

    for(unsigned int i = 0; i < NUM_DPIS; i++) {
        const uint8_t *color = cfg + OFF_DPI_COLOR + i * 3;

        if(!slot_enabled(cfg, i)) {
            printf("[ ] ");
        } else {
            ++rank;
            if(rank == get_active_rank(cfg)) {
                printf(use_color ? "\033[1m[*]\033[0m " : "[*] ");
            } else {
                printf("[x] ");
            }
        }
        printf("DPI setting %u: ", i + 1);
        if(xy) {
            printf("%u/%u DPI\t", raw_to_dpi(sensor, cfg[OFF_DPI + i * 2]),
                   raw_to_dpi(sensor, cfg[OFF_DPI + i * 2 + 1]));
        } else {
            printf("%u DPI\t", raw_to_dpi(sensor, cfg[OFF_DPI + i]));
        }
        print_color(color[0], color[1], color[2]);
        printf("\n");
    }
}

static void print_config(const uint8_t *cfg, int len, enum led_order order)
{
    uint8_t sensor = cfg[OFF_SENSOR];
    unsigned int rate = raw_to_polling_rate(cfg[OFF_RATE_FLAGS] & 0x0f);

    if(sensor_name(sensor)) {
        printf("Sensor:             %s (up to %u DPI)\n", sensor_name(sensor), sensor_max_dpi(sensor));
    } else {
        printf("Sensor:             unknown (0x%02x)\n", sensor);
    }
    if(rate) {
        printf("Polling rate:       %u Hz\n", rate);
    } else {
        printf("Polling rate:       unknown (0x%x)\n", cfg[OFF_RATE_FLAGS] & 0x0f);
    }
    if(has_field(len, OFF_LIFT_OFF, 1)) {
        uint8_t lod = cfg[OFF_LIFT_OFF];
        if(lod == 1 || lod == 2) {
            printf("Lift-off distance:  %d mm\n", lod + 1);
        } else {
            printf("Lift-off distance:  unknown (0x%02x)\n", lod);
        }
    }
    printf("XY DPI independent: %s\n", is_xy_independent(cfg) ? "yes" : "no");
    print_dpi_settings(cfg);
    printf("  [*] active   [x] enabled   [ ] disabled\n");
    print_effect(cfg, len, order);
}

/* ------------------------------------------------------------------ */
/* Changing the configuration                                           */
/* ------------------------------------------------------------------ */

/* All apply_* functions only modify the in-memory block and return 0 or -1
 * after printing a message. Nothing is sent to the mouse until every one of
 * them succeeded.
 */

static int apply_dpi(uint8_t *cfg, const struct request *req)
{
    uint8_t sensor = cfg[OFF_SENSOR];
    unsigned int max = sensor_max_dpi(sensor);
    unsigned int rank = get_active_rank(cfg);

    if(!max) {
        fprintf(stderr, "--set-dpi: unknown sensor type 0x%02x, cannot encode DPI values\n", sensor);
        return -1;
    }
    for(int i = 0; i < req->dpi_count; i++) {
        if(req->dpi[i] > max) {
            fprintf(stderr, "--set-dpi: %u exceeds the %u DPI limit of the %s sensor\n",
                    req->dpi[i], max, sensor_name(sensor));
            return -1;
        }
    }

    if(is_xy_independent(cfg)) {
        /* Fall back to the coupled layout, keeping the X value of each slot. */
        for(int i = 0; i < NUM_DPI_SLOTS; i++) {
            cfg[OFF_DPI + i] = cfg[OFF_DPI + i * 2];
        }
        memset(cfg + OFF_DPI + NUM_DPI_SLOTS, 0, NUM_DPI_SLOTS);
        cfg[OFF_RATE_FLAGS] &= (uint8_t)~FLAG_XY_INDEPENDENT;
        fprintf(stderr, "Note: independent X/Y DPI is switched off by --set-dpi\n");
    }

    for(int i = 0; i < req->dpi_count; i++) {
        cfg[OFF_DPI + i] = dpi_to_raw(sensor, req->dpi[i]);
    }
    cfg[OFF_DPI_DISABLED] = (uint8_t)(0xff << req->dpi_count);

    /* Keep the active setting valid for the new number of settings. */
    if(rank < 1) {
        rank = 1;
    }
    if(rank > (unsigned int)req->dpi_count) {
        rank = (unsigned int)req->dpi_count;
    }
    set_dpi_count_active(cfg, (unsigned int)req->dpi_count, rank);
    return 0;
}

static int apply_select(uint8_t *cfg, const struct request *req)
{
    unsigned int slot = req->select - 1;
    unsigned int rank = 0;

    if(!slot_enabled(cfg, slot)) {
        fprintf(stderr, "--select-dpi: DPI setting %u is not enabled\n", req->select);
        return -1;
    }
    for(unsigned int i = 0; i <= slot; i++) {
        if(slot_enabled(cfg, i)) {
            ++rank;
        }
    }
    set_dpi_count_active(cfg, get_dpi_count(cfg), rank);
    return 0;
}

static void apply_dpi_colors(uint8_t *cfg, const struct request *req)
{
    /* Unlike the effect colors these are stored as plain RGB. */
    for(int i = 0; i < req->dpi_color_count; i++) {
        uint8_t *p = cfg + OFF_DPI_COLOR + i * 3;
        p[0] = (uint8_t)(req->dpi_color[i] >> 16);
        p[1] = (uint8_t)(req->dpi_color[i] >> 8);
        p[2] = (uint8_t)req->dpi_color[i];
    }
}

static int apply_effect(uint8_t *cfg, int len, enum led_order order, const struct request *req)
{
    const struct effect *fx = req->effect;

    if(order == LED_NONE || cfg[OFF_EFFECT] == EFFECT_NOT_SUPPORTED) {
        fprintf(stderr, "This mouse has no configurable lighting\n");
        return -1;
    }
    if(!fx) {
        /* Parameters without --set-effect apply to the current effect. */
        fx = effect_by_code(cfg[OFF_EFFECT]);
        if(!fx) {
            fprintf(stderr, "The current RGB effect (0x%02x) is unknown; use --set-effect\n",
                    cfg[OFF_EFFECT]);
            return -1;
        }
    }

    if(req->have_brightness && !fx->has_brightness) {
        fprintf(stderr, "--set-brightness: effect '%s' has no brightness setting\n", fx->name);
        return -1;
    }
    if(req->have_speed && !fx->has_speed) {
        fprintf(stderr, "--set-speed: effect '%s' has no speed setting\n", fx->name);
        return -1;
    }
    if(req->have_colors) {
        if(!fx->color_off) {
            fprintf(stderr, "--set-colors: effect '%s' has no color setting\n", fx->name);
            return -1;
        }
        if(req->color_count < fx->min_colors || req->color_count > fx->max_colors) {
            if(fx->min_colors == fx->max_colors) {
                fprintf(stderr, "--set-colors: effect '%s' takes exactly %d color(s)\n", fx->name,
                        fx->min_colors);
            } else {
                fprintf(stderr, "--set-colors: effect '%s' takes %d to %d colors\n", fx->name,
                        fx->min_colors, fx->max_colors);
            }
            return -1;
        }
    }

    /* Shorter configuration blocks lack the fields of some effects. */
    if((fx->mode_off && !has_field(len, fx->mode_off, 1)) ||
       (fx->color_off && !has_field(len, fx->color_off, fx->max_colors * 3))) {
        fprintf(stderr, "Effect '%s' is not available on this mouse\n", fx->name);
        return -1;
    }

    cfg[OFF_EFFECT] = fx->code;
    if(req->have_brightness) {
        cfg[fx->mode_off] = (uint8_t)((cfg[fx->mode_off] & 0x0f) | (req->brightness << 4));
    }
    if(req->have_speed) {
        cfg[fx->mode_off] = (uint8_t)((cfg[fx->mode_off] & 0xf0) | req->speed);
    }
    if(req->have_colors) {
        for(int i = 0; i < req->color_count; i++) {
            set_effect_color(cfg + fx->color_off + i * 3, order, req->colors[i]);
        }
        if(fx->count_off) {
            cfg[fx->count_off] = (uint8_t)req->color_count;
        }
    }
    return 0;
}

/* Apply every requested change to `cfg`. Returns 0 or -1. */
static int apply_request(uint8_t *cfg, int len, enum led_order order, const struct request *req)
{
    if(req->have_rate) {
        cfg[OFF_RATE_FLAGS] = (uint8_t)((cfg[OFF_RATE_FLAGS] & 0xf0) | polling_rate_to_raw(req->rate));
    }
    if(req->have_dpi && apply_dpi(cfg, req)) {
        return -1;
    }
    if(req->have_select && apply_select(cfg, req)) {
        return -1;
    }
    if(req->have_dpi_color) {
        apply_dpi_colors(cfg, req);
    }
    if((req->effect || req->have_colors || req->have_brightness || req->have_speed) &&
       apply_effect(cfg, len, order, req)) {
        return -1;
    }
    return 0;
}

/* Print the bytes that differ. Returns the number of differing bytes.
 * The four header bytes are set by write_config() and are not compared.
 */
static int diff_config(const uint8_t *before, const uint8_t *after, int len, int print)
{
    int changed = 0;

    for(int i = 4; i < len; i++) {
        if(before[i] != after[i]) {
            if(print) {
                printf("  offset %3d: %02x -> %02x\n", i, before[i], after[i]);
            }
            changed++;
        }
    }
    return changed;
}

/* ------------------------------------------------------------------ */
/* Modes                                                                */
/* ------------------------------------------------------------------ */

static int run_listen(hid_device *dev, uint8_t sensor, int verbose)
{
    printf("Listening for DPI changes, press Ctrl-C to stop.\n");
    fflush(stdout);

    for(;;) {
        uint8_t buf[64];
        int res = hid_read_timeout(dev, buf, sizeof(buf), -1);

        if(res < 0) {
            print_hid_error(dev, "read input report");
            return EXIT_DEVICE;
        }
        /* This interface also carries keyboard and media key reports. */
        if(res != DPI_EVENT_SIZE || buf[0] != REPORT_ID_DPI_EVENT) {
            if(verbose && res > 0) {
                fprintf(stderr, "Ignoring input report 0x%02x (%d bytes)\n", buf[0], res);
            }
            continue;
        }
        printf("Active DPI setting: %d, X DPI: %u, Y DPI: %u\n", buf[2] & 0x0f,
               raw_to_dpi(sensor, buf[3]), raw_to_dpi(sensor, buf[4]));
        fflush(stdout);
    }
}

static void print_battery(hid_device *dev)
{
    struct battery_info battery;

    if(get_battery_status(dev, &battery)) {
        printf("Battery:            not available\n");
        return;
    }
    printf("Battery:            %d%% (%s", battery.level,
           battery.charging ? "charging" : "discharging");
    if(battery.voltage_mv > 0) {
        printf(", %.2f V", battery.voltage_mv / 1000.0);
    }
    printf(")\n");
}

static int run_set(hid_device *dev, uint8_t *cfg, int len, const struct known_device *known,
                   const char *firmware, const struct request *req)
{
    uint8_t original[CONFIG_REPORT_SIZE];
    enum led_order order = known ? known->led : LED_RBG;
    int changed = 0;
    int old_debounce = -1;

    if(!known && !req->force && !req->dry_run) {
        fprintf(stderr, "Firmware version '%s' is not known for this USB ID; refusing to write.\n"
                        "Check the result of --info and --dry-run first. "
                        "Use --force to write anyway.\n",
                firmware);
        return EXIT_DEVICE;
    }

    memcpy(original, cfg, CONFIG_REPORT_SIZE);
    if(apply_request(cfg, len, order, req)) {
        return EXIT_USAGE;
    }
    changed = diff_config(original, cfg, len, req->dry_run || req->verbose);

    if(req->have_debounce) {
        if(len <= CONFIG_SIZE_MIN) {
            fprintf(stderr, "--set-debounce-time: not supported by this mouse\n");
            return EXIT_USAGE;
        }
        old_debounce = read_debounce_time(dev);
        if(old_debounce < 0) {
            return EXIT_DEVICE;
        }
    }

    if(req->dry_run) {
        printf("Dry run: %d configuration byte(s) would change.\n", changed);
        if(req->have_debounce) {
            printf("Dry run: debounce time %d ms -> %u ms.\n", old_debounce, req->debounce);
        }
        return EXIT_OK;
    }

    if(changed) {
        if(write_config(dev, cfg, len)) {
            return EXIT_DEVICE;
        }
        printf("Configuration written (%d byte(s) changed).\n", changed);
    } else if(wants_config_change(req)) {
        printf("Configuration already has the requested values; nothing written.\n");
    }

    if(req->have_debounce) {
        if((unsigned int)old_debounce == req->debounce) {
            printf("Debounce time is already %u ms; nothing written.\n", req->debounce);
        } else {
            if(send_command(dev, CMD_DEBOUNCE, (uint8_t)(req->debounce / 2), "set debounce time")) {
                if(changed) {
                    fprintf(stderr, "Note: the configuration was written, "
                                    "only the debounce time failed.\n");
                }
                return EXIT_DEVICE;
            }
            printf("Debounce time changed from %d ms to %u ms.\n", old_debounce, req->debounce);
        }
    }
    return EXIT_OK;
}

int main(int argc, char *argv[])
{
    struct request req;
    struct candidate cands[MAX_CANDIDATES];
    const struct candidate *chosen = NULL;
    const struct known_device *known = NULL;
    hid_device *dev = NULL;
    uint8_t cfg[CONFIG_REPORT_SIZE];
    char firmware[5] = "";
    int count = 0;
    int len = 0;
    int rc = EXIT_DEVICE;

    if(argc == 1) {
        print_help(stderr);
        return EXIT_USAGE;
    }
    if(parse_args(argc, argv, &req)) {
        return EXIT_USAGE;
    }
    if(req.help) {
        print_help(stdout);
        return EXIT_OK;
    }
    if(req.version) {
        printf("gloriousctl %s\n", GLORIOUSCTL_VERSION);
        return EXIT_OK;
    }

    use_color = isatty(STDOUT_FILENO);

    if(hid_init()) {
        fprintf(stderr, "Failed to initialise HIDAPI\n");
        return EXIT_DEVICE;
    }

    count = find_candidates(cands, MAX_CANDIDATES);
    if(count < 0) {
        count = 0;
        goto out;
    }
    if(count == 0) {
        fprintf(stderr, "No supported device found.\n");
        goto out;
    }
    if(req.list) {
        print_candidates(stdout, cands, count);
        rc = EXIT_OK;
        goto out;
    }

    if(req.device) {
        for(int i = 0; i < count; i++) {
            if(!strcmp(cands[i].path, req.device)) {
                chosen = &cands[i];
            }
        }
        if(!chosen) {
            fprintf(stderr, "'%s' is not the configuration interface of a supported mouse.\n"
                            "Candidates:\n",
                    req.device);
            print_candidates(stderr, cands, count);
            goto out;
        }
    } else if(count > 1) {
        fprintf(stderr, "More than one supported mouse is connected; pick one with --device:\n");
        print_candidates(stderr, cands, count);
        goto out;
    } else {
        chosen = &cands[0];
    }

    if(req.verbose) {
        fprintf(stderr, "Opening device %s\n", chosen->path);
    }
    dev = hid_open_path(chosen->path);
    if(!dev) {
        print_hid_error(NULL, "Failed to open HID device");
        fprintf(stderr, "Check the permissions of %s (see the udev rule in the README).\n",
                chosen->path);
        goto out;
    }

    if(read_firmware_version(dev, firmware)) {
        goto out;
    }
    known = find_known_device(chosen->vid, chosen->pid, firmware);
    if(known && !known->supported) {
        fprintf(stderr, "%s (firmware %s) uses a protocol variant that is not supported.\n",
                known->name, firmware);
        goto out;
    }

    len = read_config(dev, cfg);
    if(len < 0) {
        goto out;
    }
    if(req.verbose) {
        fprintf(stderr, "Configuration block, %d bytes:\n", len);
        hex_dump(stderr, cfg, (size_t)len);
    }

    if(req.info) {
        printf("Device:             %s (%04x:%04x)\n", known ? known->name : "unknown model",
               chosen->vid, chosen->pid);
        printf("Firmware version:   %s%s\n", firmware,
               known ? "" : " (unknown, writing requires --force)");
        print_config(cfg, len, known ? known->led : LED_RBG);
        if(len > CONFIG_SIZE_MIN) {
            int debounce = read_debounce_time(dev);
            if(debounce >= 0) {
                printf("Debounce time:      %d ms\n", debounce);
            }
        }
        if(known && known->has_battery) {
            print_battery(dev);
        }
        rc = EXIT_OK;
    } else if(req.listen) {
        rc = run_listen(dev, cfg[OFF_SENSOR], req.verbose);
    } else {
        rc = run_set(dev, cfg, len, known, firmware, &req);
    }

out:
    if(dev) {
        hid_close(dev);
    }
    free_candidates(cands, count);
    hid_exit();
    return rc;
}
