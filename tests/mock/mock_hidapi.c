/* In-memory HID mouse for `make check`. No system or USB I/O happens here.
 *
 * Behaviour is selected with environment variables:
 *   MOCK_PIDS   comma separated hex product IDs that are "connected"
 *               (default "0036", "none" for no device). Every mouse exposes
 *               interface 0 and 1 and lists interface 1 twice, like HIDAPI
 *               does for a path with several usage collections.
 *   MOCK_FW     firmware string (default "V103")
 *   MOCK_CFG    default | short | badheader | xy | len123 | pmw3389 |
 *               badsensor | noled | rave | breathing7 | unknownfx
 *   MOCK_FAIL   open | cfgget | cfgset | shortwrite | debounceget |
 *               debounceset | fwlen
 *
 * Every feature report sent by the program is logged to stderr with a
 * "MOCK" prefix so tests can assert on what would have reached the mouse.
 */
#include <hidapi/hidapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Configuration block read from a wired Glorious Model O, firmware V103. */
static const unsigned char v103_config[131] = {
    0x04, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, 0x06, 0x04, 0x34, 0xf0, 0x03, 0x07, 0x0f,
    0x1f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x00,
    0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0xff, 0x46, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x01, 0x00, 0x40, 0xff, 0x00, 0x00, 0x02, 0x07, 0xff, 0x00,
    0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0xff, 0x00, 0xff,
    0xff, 0xff, 0xff, 0x42, 0x02, 0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0xff,
    0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfa, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0x00,
    0x00, 0xff, 0x00, 0x00, 0x42, 0x00, 0xff, 0x00, 0xfa, 0x03, 0x6a, 0x02, 0x42, 0x02, 0xff, 0x00,
    0x00, 0x01, 0x00,
};

static unsigned char config[520];
static int config_len = 131;
static unsigned char last_cmd[6];
static unsigned char debounce_raw = 5; /* 10 ms */
static int listen_step = 0;

static const char *env(const char *name, const char *fallback)
{
    const char *value = getenv(name);
    return value && *value ? value : fallback;
}

static int is(const char *name, const char *value)
{
    return !strcmp(env(name, ""), value);
}

static void load_config(void)
{
    const char *kind = env("MOCK_CFG", "default");

    memset(config, 0, sizeof(config));
    memcpy(config, v103_config, sizeof(v103_config));
    config_len = 131;

    if(!strcmp(kind, "short")) {
        config_len = 16;
    } else if(!strcmp(kind, "badheader")) {
        config[1] = 0x12;
    } else if(!strcmp(kind, "xy")) {
        /* Independent X/Y: 400/800, 1600/3200 in two enabled slots. */
        config[10] |= 0x80;
        config[11] = 0x12;
        config[12] = 0xfc;
        memset(config + 13, 0, 16);
        config[13] = 0x03;
        config[14] = 0x07;
        config[15] = 0x0f;
        config[16] = 0x1f;
    } else if(!strcmp(kind, "len123")) {
        config_len = 123;
        memset(config + 123, 0, sizeof(config) - 123);
    } else if(!strcmp(kind, "pmw3389")) {
        config[9] = 0x0f;
    } else if(!strcmp(kind, "badsensor")) {
        config[9] = 0x77;
    } else if(!strcmp(kind, "noled")) {
        config[53] = 0xff;
    } else if(!strcmp(kind, "rave")) {
        config[53] = 0x07;
    } else if(!strcmp(kind, "breathing7")) {
        config[53] = 0x03;
    } else if(!strcmp(kind, "unknownfx")) {
        config[53] = 0x06;
    }
}

int hid_init(void)
{
    load_config();
    return 0;
}

int hid_exit(void)
{
    fprintf(stderr, "MOCK EXIT\n");
    return 0;
}

static struct hid_device_info *new_info(const char *path, unsigned short pid, int interface_number,
                                        struct hid_device_info *next)
{
    struct hid_device_info *info = calloc(1, sizeof(*info));
    info->path = strdup(path);
    info->vendor_id = 0x258a;
    info->product_id = pid;
    info->interface_number = interface_number;
    info->next = next;
    return info;
}

struct hid_device_info *hid_enumerate(unsigned short vendor_id, unsigned short product_id)
{
    struct hid_device_info *list = NULL;
    char pids[64];
    int index = 0;

    if(vendor_id != 0x258a) {
        return NULL;
    }
    snprintf(pids, sizeof(pids), "%s", env("MOCK_PIDS", "0036"));
    for(char *tok = strtok(pids, ","); tok; tok = strtok(NULL, ","), index++) {
        char path[32];

        if(strtoul(tok, NULL, 16) != product_id || !strcmp(tok, "none")) {
            continue;
        }
        snprintf(path, sizeof(path), "/dev/mock%d-if1", index);
        list = new_info(path, product_id, 1, list);
        list = new_info(path, product_id, 1, list);
        snprintf(path, sizeof(path), "/dev/mock%d-if0", index);
        list = new_info(path, product_id, 0, list);
    }
    return list;
}

void hid_free_enumeration(struct hid_device_info *devs)
{
    while(devs) {
        struct hid_device_info *next = devs->next;
        free(devs->path);
        free(devs);
        devs = next;
    }
}

hid_device *hid_open_path(const char *path)
{
    if(is("MOCK_FAIL", "open")) {
        return NULL;
    }
    fprintf(stderr, "MOCK OPEN %s\n", path);
    return (hid_device *)config;
}

int hid_send_feature_report(hid_device *dev, const unsigned char *data, size_t length)
{
    (void)dev;

    if(data[0] == 0x05) {
        fprintf(stderr, "MOCK CMD %02x %02x\n", data[1], data[2]);
        if(data[1] == 0x1a && data[2] != 0) {
            if(is("MOCK_FAIL", "debounceset")) {
                return -1;
            }
            debounce_raw = data[2];
        }
        memcpy(last_cmd, data, sizeof(last_cmd));
        return (int)length;
    }

    fprintf(stderr, "MOCK CFGSET id=%02x cmd=%02x wlen=%d len=%zu diff:", data[0], data[1], data[3],
            length);
    for(size_t i = 4; i < length && i < sizeof(config); i++) {
        if(data[i] != config[i]) {
            fprintf(stderr, " %zu:%02x>%02x", i, config[i], data[i]);
        }
    }
    fprintf(stderr, "\n");
    if(is("MOCK_FAIL", "cfgset")) {
        return -1;
    }
    if(is("MOCK_FAIL", "shortwrite")) {
        return 131;
    }
    return (int)length;
}

int hid_get_feature_report(hid_device *dev, unsigned char *data, size_t length)
{
    (void)dev;

    if(data[0] == 0x04) {
        if(is("MOCK_FAIL", "cfgget")) {
            return -1;
        }
        memcpy(data, config, length < sizeof(config) ? length : sizeof(config));
        return config_len;
    }

    memcpy(data, last_cmd, sizeof(last_cmd));
    switch(last_cmd[1]) {
    case 0x01:
        if(is("MOCK_FAIL", "fwlen")) {
            return 5;
        }
        memcpy(data + 2, env("MOCK_FW", "V103"), 4);
        break;
    case 0x1a:
        if(is("MOCK_FAIL", "debounceget")) {
            return -1;
        }
        data[2] = debounce_raw;
        break;
    default:
        break;
    }
    return 6;
}

int hid_read_timeout(hid_device *dev, unsigned char *data, size_t length, int milliseconds)
{
    /* A key press, a media key, a DPI change, then the mouse is unplugged. */
    static const unsigned char keyboard[8] = { 0x01, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00 };
    static const unsigned char media[4] = { 0x02, 0x01, 0x00, 0x00 };
    static const unsigned char dpi[8] = { 0x07, 0x01, 0x62, 0x07, 0x07, 0x00, 0x00, 0x00 };

    (void)dev;
    (void)length;
    (void)milliseconds;

    switch(listen_step++) {
    case 0: memcpy(data, keyboard, sizeof(keyboard)); return sizeof(keyboard);
    case 1: memcpy(data, media, sizeof(media)); return sizeof(media);
    case 2: memcpy(data, dpi, sizeof(dpi)); return sizeof(dpi);
    default: return -1;
    }
}

const wchar_t *hid_error(hid_device *dev)
{
    (void)dev;
    return L"mock failure";
}

void hid_close(hid_device *dev)
{
    (void)dev;
    fprintf(stderr, "MOCK CLOSE\n");
}
