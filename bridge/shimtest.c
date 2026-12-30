/* Calls the DLL the way DJIService.exe does. "fake": stress against djibridged --fake.
 * "version": sends one DUML version query (set 0, id 1) and prints the reply. */
#include <windows.h>
#include <stdio.h>
#include "usb0dji.h"
typedef struct usb_dev_handle H;
#define F(r, n, ...) static r(__cdecl *n) __VA_ARGS__;
F(void, usb_init, (void)) F(int, usb_find_busses, (void)) F(int, usb_find_devices, (void)) F(struct usb_bus *, usb_get_busses, (void))
F(H *, usb_open, (struct usb_device *)) F(int, usb_close, (H *)) F(int, usb_set_configuration, (H *, int)) F(int, usb_claim_interface, (H *, int))
F(int, usb_release_interface, (H *, int)) F(char *, usb_strerror, (void)) F(int, usb_bulk_read, (H *, int, char *, int, int))
F(int, usb_bulk_setup_async, (H *, void **, unsigned char)) F(int, usb_submit_async, (void *, char *, int)) F(int, usb_reap_async, (void *, int)) F(int, usb_free_async, (void **))
#define CK(c) do { if (!(c)) { printf("FAIL line %d: %s (%s)\n", __LINE__, #c, usb_strerror()); fflush(stdout); ExitProcess(1); } } while (0)
static unsigned crc(const uint8_t *p, int n, unsigned c, unsigned poly) { while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ poly : c >> 1; } return c; }
static H *h; static volatile LONG got, bad;
static int put(void *c, char *b, int n) { int r = usb_submit_async(c, b, n); if (r < 0) return r; for (int i = 0; i < 5; i++) if ((r = usb_reap_async(c, 150)) >= n) break; return r; }
static DWORD WINAPI reader(void *a) {
  uint32_t want = 0; int idle = 0; static uint32_t b[0x8000]; (void)a;
  while (idle < 10) { int r = usb_bulk_read(h, 0x85, (char *)b, sizeof b, 70); if (r == -116) { idle++; continue; } if (r < 0 || r % 4) { bad++; break; } idle = 0; for (int i = 0; i < r / 4; i++) if (b[i] != want++) bad++; got += r; }
  return 0;
}
/* A window like DJIService's: rescans on DBT_DEVNODES_CHANGED and prints each change. */
static LRESULT CALLBACK wnd(HWND w, UINT m, WPARAM p, LPARAM l) {
  static int last = -1; if (m != WM_DEVICECHANGE || p != 7) return DefWindowProcW(w, m, p, l);
  usb_find_busses(); usb_find_devices(); int n = 0; for (struct usb_device *u = usb_get_busses()->devices; u; u = u->next) n++;
  if (n != last) { printf("%d ", n); fflush(stdout); last = n; } return 0;
}
int main(int c, char **v) {
  HMODULE m = LoadLibraryA("libusb0_dji.dll"); if (!m) { printf("FAIL load %lu\n", GetLastError()); return 1; }
#define G(n) if (!(n = (void *)GetProcAddress(m, #n))) { puts("FAIL no " #n); return 1; }
  G(usb_init) G(usb_find_busses) G(usb_find_devices) G(usb_get_busses) G(usb_open) G(usb_close) G(usb_set_configuration) G(usb_claim_interface)
  G(usb_release_interface) G(usb_strerror) G(usb_bulk_read) G(usb_bulk_setup_async) G(usb_submit_async) G(usb_reap_async) G(usb_free_async)
  usb_init(); usb_find_busses(); usb_find_devices(); struct usb_device *first = usb_get_busses()->devices, *d = NULL;
  for (struct usb_device *u = first; u; u = u->next) { uint8_t *b = (uint8_t *)u; /* the reads of DJIService.exe at 0x753ce5 */
    uint8_t *cf = *(uint8_t **)(b + 0x41e), *al = **(uint8_t ***)(cf + 9), *ep = *(uint8_t **)(al + 9);
    printf("device %04x:%04x bcd %04x interface %d ep %02x %02x\n", *(uint16_t *)(b + 0x414), *(uint16_t *)(b + 0x416), *(uint16_t *)(b + 0x418), al[2], ep[2], ep[0x11 + 2]);
    if (al[2] == 4) d = u; }
  if (c > 1 && !strcmp(v[1], "replug")) {
    WNDCLASSW k = {.lpfnWndProc = wnd, .hInstance = GetModuleHandle(0), .lpszClassName = L"DevFinderMgrClass"}; RegisterClassW(&k);
    CK(CreateWindowExW(0, k.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 1, 1, 0, 0, k.hInstance, 0)); printf("devices seen: "); fflush(stdout);
    MSG m; for (DWORD t = GetTickCount(); GetTickCount() - t < 17000; Sleep(20)) while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    puts(""); return 0;
  }
  CK(d); CK(*(uint16_t *)((char *)d + 0x414) == 0x2ca3); usb_find_devices(); CK(usb_get_busses()->devices == first);
  if (c < 2) return 0;
  void *o; h = usb_open(d); CK(h); CK(!usb_set_configuration(h, 1)); CK(!usb_claim_interface(h, 4)); CK(!usb_bulk_setup_async(h, &o, 4));
  if (!strcmp(v[1], "fake")) {
    static uint32_t b[512]; uint32_t k = 0; DWORD t = GetTickCount(); HANDLE th = CreateThread(0, 0, reader, 0, 0, 0);
    for (int i = 0; i < 4000; i++) { for (int j = 0; j < 512; j++) b[j] = k++; CK(put(o, (char *)b, sizeof b) == sizeof b); }
    DWORD e = GetTickCount() - t; WaitForSingleObject(th, INFINITE); printf("stress: 4000 writes of 2048 B in %lu ms, read %ld, wrong %ld\n", e, got, bad); CK(got == 4000 * 2048 && !bad);
    t = GetTickCount(); CK(usb_bulk_read(h, 0x85, (char *)b, sizeof b, 70) == -116); e = GetTickCount() - t; printf("empty read: %lu ms\n", e); CK(e >= 50 && e < 200);
    CK(put(o, "STALLED", 7) == -116); puts("stalled write: timed out"); CK(put(o, "abcd", 4) == 4); CK(usb_bulk_read(h, 0x85, (char *)b, sizeof b, 70) == 4);
    uint8_t f[13] = {0x55, 13, 4, 0, 0x2a, 0x1f, 1, 0, 0x40, 0, 7}; f[3] = crc(f, 3, 0x77, 0x8c); CK(put(o, (char *)f, 13) == 13); CK(usb_bulk_read(h, 0x85, (char *)b, sizeof b, 70) == -116); puts("upgrade command: blocked");
  } else {
    uint8_t f[13] = {0x55, 13, 4, 0, 0x2a, 0x1f, 0x10, 0x27, 0x40, 0, 1}; static uint8_t r[0x20000]; f[3] = crc(f, 3, 0x77, 0x8c); unsigned x = crc(f, 11, 0x3692, 0x8408); f[11] = x; f[12] = x >> 8;
    CK(put(o, (char *)f, 13) == 13); int seen = 0;
    for (int i = 0; i < 25; i++) { int n = usb_bulk_read(h, 0x85, (char *)r, sizeof r, 70); if (n == -116) continue; CK(n >= 0);
      for (int j = 0; j + 13 <= n;) { int l = r[j + 1] | (r[j + 2] & 3) << 8; if (r[j] != 0x55 || l < 13 || j + l > n || crc(r + j, 3, 0x77, 0x8c) != r[j + 3]) { j++; continue; }
        if (r[j + 9] == 0 && r[j + 10] == 1 && r[j + 8] & 0x80) { seen++; unsigned z = crc(r + j, l - 2, 0x3692, 0x8408); printf("version reply from %02x, %d bytes, CRC %s: ", r[j + 4], l, z == (r[j + l - 2] | r[j + l - 1] << 8u) ? "ok" : "BAD"); for (int k = 11; k < l - 2; k++) putchar(r[j + k] >= 32 && r[j + k] < 127 ? r[j + k] : '.'); puts(""); } j += l; } }
    printf("%d version replies\n", seen);
  }
  CK(!usb_free_async(&o)); CK(!usb_release_interface(h, 4)); CK(!usb_close(h)); puts("PASS"); return 0;
}
