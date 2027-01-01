/* Finds the DUML frames in a byte stream. The app packs frames back to back into fixed-size writes, so a frame
 * often starts in one write and ends in the next. A frame: 0x55, length (10 bits) and version, CRC-8 of these three,
 * from, to, sequence (2), flags, command set, command id, payload, CRC-16 (2). */
#pragma once
#include <stdint.h>
#include <string.h>
#define DUML_HEAD 11
#define DUML_MIN 13
struct duml { uint8_t h[DUML_HEAD]; int have, skip; }; /* zeroed at the start of a stream */

static inline uint8_t duml_crc8(const uint8_t *p, int n) {
  uint8_t c = 0x77; while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0x8c : c >> 1; } return c;
}
static inline uint16_t duml_crc16(const uint8_t *p, int n) {
  uint16_t c = 0x3692; while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0x8408 : c >> 1; } return c;
}
static inline int duml_len(const uint8_t *p) { return p[1] | (p[2] & 3) << 8; }
static inline int duml_start(const uint8_t *p) { return p[0] == 0x55 && duml_len(p) >= DUML_MIN && duml_crc8(p, 3) == p[3]; }
/* 1 if p starts with a complete frame whose both checksums are right */
static inline int duml_whole(const uint8_t *p, int n) {
  if (n < DUML_MIN || !duml_start(p)) return 0;
  int l = duml_len(p); return l <= n && duml_crc16(p, l - 2) == (p[l - 2] | p[l - 1] << 8);
}
/* The known firmware upgrade commands: set 0, 0x07 enter loader .. 0x0b reboot */
static inline int duml_upgrade(const uint8_t *h) { return h[9] == 0 && h[10] >= 7 && h[10] <= 0x0b; }

/* Takes the stream's next n bytes and calls f for the header of each frame that is complete with them. What is
 * inside a frame is never searched: firmware data can look like a header. */
static inline void duml_feed(struct duml *d, const uint8_t *p, int n, void (*f)(void *, const uint8_t *), void *a) {
  /* the frame before was cut off (a write that failed or was given up): start again with this one */
  if ((d->skip || d->have) && duml_whole(p, n)) memset(d, 0, sizeof *d);
  for (int i = 0; i < n;) {
    if (d->skip) { int k = d->skip < n - i ? d->skip : n - i; i += k; d->skip -= k; continue; }
    d->h[d->have++] = p[i++];
    while (d->have && (d->h[0] != 0x55 || (d->have >= 4 && !duml_start(d->h)))) memmove(d->h, d->h + 1, --d->have);
    if (d->have == DUML_HEAD) { f(a, d->h); d->skip = duml_len(d->h) - DUML_HEAD; d->have = 0; }
  }
}
