/* Wire protocol between libusb0_dji.dll (Wine) and djibridged (Linux). Little endian, 127.0.0.1 only. */
#pragma once
#include <stdint.h>
#define BR_PORT 47320
#define BR_MAGIC "DJIBRG01"
#define BR_MAX (1u << 20)
enum { OP_LIST = 1, OP_OPEN, OP_CLOSE, OP_CLAIM, OP_RELEASE, OP_READ, OP_WRITE, OP_SUBMIT, OP_REAP, OP_FREE };
/* The first bytes of every connection. A client's handles are closed with its last connection. */
struct br_hello { char magic[8]; uint64_t client; };
struct br_req { uint32_t op, a, b, c, d, len; };  /* then len bytes */
struct br_rsp { int32_t ret; uint32_t len; };     /* then len bytes */
/* One entry per DUML interface (class ff/43): Windows gives each interface a device of its own, and the app
 * picks the device whose first interface has the number it wants. ep: address, attributes, packet size (LE). */
struct br_dev { uint8_t bus, addr, desc[18], conf[9], intf[9], ep[4][7]; };
/* libusb-win32 error numbers (MSVC errno), not Linux ones */
#define W_EIO 5
#define W_ENOMEM 12
#define W_EBUSY 16
#define W_EINVAL 22
#define W_ETIMEDOUT 116
