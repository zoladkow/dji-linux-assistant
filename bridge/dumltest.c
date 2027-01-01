/* Tests duml.h: the frames are found wherever the writes cut the stream, and nothing inside a frame is. */
#include <stdio.h>
#include <stdlib.h>
#include "duml.h"
#define CK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
struct got { int frames, up; };
static void see(void *a, const uint8_t *h) { struct got *g = a; g->frames++; g->up += duml_upgrade(h); }
static int frame(uint8_t *o, int id, const uint8_t *pay, int n) {
  int l = n + DUML_MIN; uint8_t h[DUML_HEAD] = {0x55, l, 4 | l >> 8, 0, 0x2a, 0xbc, 1, 0, 0x40, 0, id};
  h[3] = duml_crc8(h, 3); memcpy(o, h, sizeof h); if (n) memcpy(o + DUML_HEAD, pay, n);
  unsigned c = duml_crc16(o, l - 2); o[l - 2] = c; o[l - 1] = c >> 8; return l;
}
static struct got feed(struct duml *d, const uint8_t *p, int n, int w) {
  struct got g = {0}; for (int i = 0; i < n; i += w) duml_feed(d, p + i, n - i < w ? n - i : w, see, &g); return g;
}
int main(void) {
  static uint8_t s[200000]; uint8_t pay[985], cmd[64]; int n, c = frame(cmd, 7, NULL, 0); struct duml d; struct got g;
  CK(c == 13 && duml_whole(cmd, c) && duml_upgrade(cmd));

  /* firmware data that holds an upgrade command's header, at every offset, in the app's 2048-byte writes. Its
   * CRC-16 is wrong, as in random data: a frame with both checksums right at the start of a write is taken as real. */
  for (int at = 0; at <= 985 - c; at++) {
    memset(pay, 0xa5, sizeof pay); memcpy(pay + at, cmd, c); pay[at + 12] ^= 1; n = 0;
    for (int i = 0; i < 20; i++) n += frame(s + n, 0x2a, pay, sizeof pay);
    memset(&d, 0, sizeof d); g = feed(&d, s, n, 2048); CK(g.frames == 20 && !g.up && !d.skip && !d.have);
  }
  puts("firmware data that looks like a command: passed through");

  /* a real one behind that data is found, whatever the size of the writes */
  n += frame(s + n, 9, NULL, 0); n += frame(s + n, 0x2a, pay, sizeof pay);
  for (int w = 1; w <= 2100; w++) { memset(&d, 0, sizeof d); g = feed(&d, s, n, w); CK(g.frames == 22 && g.up == 1); }
  puts("upgrade command between data frames: found, also split over writes");
  for (int id = 0; id < 256; id++) { c = frame(cmd, id, NULL, 0); memset(&d, 0, sizeof d); g = feed(&d, cmd, c, c); CK(g.frames == 1 && g.up == (id >= 7 && id <= 0x0b)); }

  /* a frame that was cut off does not hide the command in the next write */
  c = frame(cmd, 7, pay, 20);
  for (int cut = 1; cut < 998; cut++) { memset(&d, 0, sizeof d); feed(&d, s, cut, cut); g = feed(&d, cmd, c, c); CK(g.up == 1); }
  puts("upgrade command after a cut-off frame: found");

  /* bytes that are no frame: the next frame is still found */
  memset(s, 0x55, 50); n = 50 + frame(s + 50, 8, NULL, 0); memset(&d, 0, sizeof d); g = feed(&d, s, n, 7); CK(g.frames == 1 && g.up == 1);
  puts("PASS"); return 0;
}
