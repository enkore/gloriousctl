/* Minimal stand-in for <hidapi/hidapi.h>, used by `make check` only.
 * It declares just the parts of the HIDAPI interface gloriousctl uses.
 */
#ifndef MOCK_HIDAPI_H
#define MOCK_HIDAPI_H

#include <stddef.h>
#include <wchar.h>

typedef struct hid_device_ hid_device;

struct hid_device_info {
    char *path;
    unsigned short vendor_id;
    unsigned short product_id;
    int interface_number;
    struct hid_device_info *next;
};

int hid_init(void);
int hid_exit(void);
struct hid_device_info *hid_enumerate(unsigned short vendor_id, unsigned short product_id);
void hid_free_enumeration(struct hid_device_info *devs);
hid_device *hid_open_path(const char *path);
int hid_send_feature_report(hid_device *dev, const unsigned char *data, size_t length);
int hid_get_feature_report(hid_device *dev, unsigned char *data, size_t length);
int hid_read_timeout(hid_device *dev, unsigned char *data, size_t length, int milliseconds);
const wchar_t *hid_error(hid_device *dev);
void hid_close(hid_device *dev);

#endif
