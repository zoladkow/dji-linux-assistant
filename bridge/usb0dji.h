/* ABI of DJI's modified libusb-win32 1.2.6.0 (libusb0_dji.dll): the device path has 1024 bytes (stock 512).
 * Everything is packed. Offsets were read from DJIService.exe and libusb0_dji.dll; the asserts keep them. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#pragma pack(push, 1)
struct usb_ep { uint8_t d[9]; void *extra; int extralen; };
struct usb_alt { uint8_t d[9]; struct usb_ep *ep; void *extra; int extralen; };
struct usb_intf { struct usb_alt *alt; int num_alt; };
struct usb_conf { uint8_t d[9]; struct usb_intf *intf; void *extra; int extralen; };
struct usb_bus;
struct usb_device {
  struct usb_device *next, *prev; char filename[1024]; struct usb_bus *bus; uint8_t desc[18];
  struct usb_conf *config; void *dev; uint8_t devnum, num_children; struct usb_device **children;
};
struct usb_bus { struct usb_bus *next, *prev; char dirname[512]; struct usb_device *devices; uint32_t location; struct usb_device *root_dev; };
struct usb_dev_handle { int fd; struct usb_bus *bus; struct usb_device *device; int config, interface_, altsetting; char pad[0x218 - 24]; void *impl; };
#pragma pack(pop)
#define OFF(t, m, o) _Static_assert(offsetof(struct t, m) == o, #t "." #m)
OFF(usb_device, bus, 0x408); OFF(usb_device, desc, 0x40c); OFF(usb_device, config, 0x41e); OFF(usb_device, children, 0x428);
OFF(usb_conf, intf, 9); OFF(usb_alt, ep, 9);
_Static_assert(sizeof(struct usb_conf) == 0x15 && sizeof(struct usb_alt) == 0x15 && sizeof(struct usb_ep) == 0x11, "packed sizes");
OFF(usb_bus, devices, 0x208); OFF(usb_dev_handle, impl, 0x218);
