/* Replacement for DJI's libusb0_dji.dll: forwards the usb_* calls to djibridged. See README.md. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include "proto.h"
#include "usb0dji.h"
#define API __declspec(dllexport) __cdecl
typedef struct usb_dev_handle H;
struct ctx { H *h; uint32_t ep, id; int state; }; /* id: the daemon's transfer; state 1: there is one */

static CRITICAL_SECTION cs; static uint64_t client; static struct usb_bus bus;
static SOCKET pool[64]; static int npool, wsa;
static char errs[256] = "no error";
static int fail(int r, const char *what) { if (r < 0) snprintf(errs, sizeof errs, "%s: error %d", what, r); return r; }

BOOL WINAPI DllMain(HINSTANCE i, DWORD why, LPVOID p) {
  (void)p;
  if (why == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(i); InitializeCriticalSection(&cs); LARGE_INTEGER q; QueryPerformanceCounter(&q);
    client = (uint64_t)GetCurrentProcessId() << 40 ^ (uint64_t)q.QuadPart; strcpy(bus.dirname, "bus-0");
  }
  return TRUE;
}
static int port(void) { char b[16]; DWORD n = GetEnvironmentVariableA("DJIBRIDGE_PORT", b, sizeof b); return n && n < sizeof b ? atoi(b) : BR_PORT; }
static int sall(SOCKET s, const void *p, int n) { const char *c = p; while (n) { int k = send(s, c, n, 0); if (k <= 0) return -1; c += k; n -= k; } return 0; }
static int rall(SOCKET s, void *p, int n) { char *c = p; while (n) { int k = recv(s, c, n, 0); if (k <= 0) return -1; c += k; n -= k; } return 0; }
static SOCKET take(void) {
  SOCKET s = INVALID_SOCKET; EnterCriticalSection(&cs);
  if (!wsa) { WSADATA w; wsa = !WSAStartup(MAKEWORD(2, 2), &w); }
  if (npool) s = pool[--npool];
  LeaveCriticalSection(&cs); if (s != INVALID_SOCKET) return s;
  s = socket(AF_INET, SOCK_STREAM, 0); if (s == INVALID_SOCKET) return s;
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port())}; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  struct br_hello h; memcpy(h.magic, BR_MAGIC, 8); h.client = client; int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
  if (connect(s, (void *)&a, sizeof a) || sall(s, &h, sizeof h)) { closesocket(s); return INVALID_SOCKET; }
  return s;
}
/* One request on a connection of its own, so a blocking read never holds up a write. */
static int call(struct br_req q, const void *in, void *out, uint32_t max) {
  SOCKET s = take(); struct br_rsp r; if (s == INVALID_SOCKET) return -W_EIO;
  if (sall(s, &q, sizeof q) || (q.len && sall(s, in, q.len)) || rall(s, &r, sizeof r) || r.len > max || (r.len && rall(s, out, r.len))) {
    /* never retried: the daemon may already have sent the data to the goggles */
    closesocket(s); EnterCriticalSection(&cs); while (npool) closesocket(pool[--npool]); LeaveCriticalSection(&cs); return -W_EIO;
  }
  EnterCriticalSection(&cs); if (npool < 64) { pool[npool++] = s; s = INVALID_SOCKET; } LeaveCriticalSection(&cs);
  if (s != INVALID_SOCKET) closesocket(s);
  return r.ret;
}
#define CALL(...) call((struct br_req){__VA_ARGS__}, NULL, NULL, 0)
#define ID(h) ((uint32_t)(uintptr_t)(h)->impl)

/* DJIService rescans only when its hidden window gets WM_DEVICECHANGE / DBT_DEVNODES_CHANGED, which Wine doesn't
 * send for our device. So a thread watches the daemon's list and posts it. The app compares devices by VID/PID/version
 * only: after a re-enumeration between two polls (new address, no gap seen) it would keep its dead handle, so the
 * next scans report no device for a moment (hide). */
static volatile LONG hide;
static void changed(void) {
  for (HWND w = NULL; (w = FindWindowExW(NULL, w, L"DevFinderMgrClass", NULL));) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid); if (pid == GetCurrentProcessId()) PostMessageW(w, WM_DEVICECHANGE, 7, 0);
  }
}
static uint32_t present(void) { /* bus and address of the first device; 0: none, or no daemon */
  struct br_dev d[32]; int n = call((struct br_req){.op = OP_LIST}, NULL, d, sizeof d); return n > 0 ? d[0].bus << 8 | d[0].addr : 0;
}
static DWORD WINAPI watch(void *a) {
  uint32_t was = present(); int again = 0; (void)a;
  for (;;) {
    Sleep(500); uint32_t now = present();
    if (now != was) {
      if (now && was) { InterlockedExchange(&hide, 1); changed(); Sleep(1500); InterlockedExchange(&hide, 0); }
      was = now; changed(); again = 6; /* Windows sends several of these, too */
    } else if (again && !--again) changed();
  }
  return 0;
}
void API usb_init(void) {
  static LONG once; if (InterlockedExchange(&once, 1)) return;
  HANDLE t = CreateThread(NULL, 0, watch, NULL, 0, NULL); if (t) CloseHandle(t);
}
void API usb_set_debug(int l) { (void)l; }
char *API usb_strerror(void) { return errs; }
struct usb_bus *API usb_get_busses(void) { return &bus; }
int API usb_find_busses(void) { static LONG once; return !InterlockedExchange(&once, 1); }
/* Devices that stay keep their struct: the app holds pointers across scans. Removed ones are
 * unlinked but never freed, because another thread may still be walking the list. */
int API usb_find_devices(void) {
  struct br_dev d[32]; int changes = 0, n = call((struct br_req){.op = OP_LIST}, NULL, d, sizeof d); if (n < 0 || hide) n = 0;
  EnterCriticalSection(&cs);
  for (struct usb_device *u = bus.devices, *nx; u; u = nx) {
    int k = 0; nx = u->next;
    while (k < n && !(d[k].bus == (uint8_t)(uintptr_t)u->dev && d[k].addr == u->devnum && !memcmp(d[k].desc, u->desc, 18) && d[k].intf[2] == u->config->intf->alt->d[2])) k++;
    if (k < n) { d[k].addr = 0; continue; }
    if (u->prev) u->prev->next = nx; else bus.devices = nx;
    if (nx) nx->prev = u->prev;
    changes++;
  }
  for (int k = 0; k < n; k++) if (d[k].addr) {
    struct node { struct usb_device u; struct usb_conf c; struct usb_intf i; struct usb_alt a; struct usb_ep e[4]; } *m = calloc(1, sizeof *m); if (!m) break;
    struct usb_device *u = &m->u; u->config = &m->c; m->c.intf = &m->i; m->i.alt = &m->a; m->i.num_alt = 1; m->a.ep = m->e;
    memcpy(m->c.d, d[k].conf, 9); memcpy(m->a.d, d[k].intf, 9); for (int e = 0; e < 4; e++) memcpy(m->e[e].d, d[k].ep[e], 7);
    snprintf(u->filename, sizeof u->filename, "\\\\.\\libusb0-%02x%02x%02x--0x%02x%02x-0x%02x%02x", d[k].bus, d[k].addr, d[k].intf[2], d[k].desc[9], d[k].desc[8], d[k].desc[11], d[k].desc[10]);
    memcpy(u->desc, d[k].desc, 18); u->bus = &bus; u->devnum = d[k].addr; u->dev = (void *)(uintptr_t)d[k].bus;
    u->next = bus.devices; if (u->next) u->next->prev = u; bus.devices = u; changes++;
  }
  LeaveCriticalSection(&cs); return changes;
}
H *API usb_open(struct usb_device *u) {
  if (!u) return NULL;
  int r = fail(CALL(OP_OPEN, (uint32_t)(uintptr_t)u->dev << 8 | u->devnum), "usb_open"); if (r < 0) return NULL;
  H *h = calloc(1, sizeof *h); if (!h) { CALL(OP_CLOSE, r); return NULL; }
  h->fd = -1; h->bus = u->bus; h->device = u; h->interface_ = h->altsetting = -1; h->impl = (void *)(uintptr_t)r; return h;
}
int API usb_close(H *h) { if (!h) return -W_EINVAL; int r = CALL(OP_CLOSE, ID(h)); free(h); return fail(r, "usb_close"); }
struct usb_device *API usb_device(H *h) { return h ? h->device : NULL; }
/* The goggles have one configuration and Linux has already set it. Setting it again would reset the
 * interfaces that the RNDIS and storage drivers use. */
int API usb_set_configuration(H *h, int c) { if (!h || c != 1) return fail(-W_EINVAL, "usb_set_configuration"); h->config = c; return 0; }
int API usb_claim_interface(H *h, int i) { if (!h) return -W_EINVAL; int r = CALL(OP_CLAIM, ID(h), i); if (!r) { h->interface_ = i; h->altsetting = 0; } return fail(r, "usb_claim_interface"); }
int API usb_release_interface(H *h, int i) { if (!h) return -W_EINVAL; int r = CALL(OP_RELEASE, ID(h), i); if (!r) h->interface_ = h->altsetting = -1; return fail(r, "usb_release_interface"); }
int API usb_bulk_read(H *h, int ep, char *b, int n, int to) {
  if (!h || n < 0) return -W_EINVAL;
  if (n > (int)BR_MAX) n = BR_MAX;
  return fail(call((struct br_req){OP_READ, ID(h), ep | 0x80, n, to, 0}, NULL, b, n), "usb_bulk_read");
}
int API usb_bulk_write(H *h, int ep, char *b, int n, int to) {
  if (!h || n < 0 || n > (int)BR_MAX) return -W_EINVAL;
  return fail(call((struct br_req){OP_WRITE, ID(h), ep & 0x7f, 0, to, n}, b, NULL, 0), "usb_bulk_write");
}
int API usb_bulk_setup_async(H *h, void **c, unsigned char ep) {
  struct ctx *x = calloc(1, sizeof *x); *c = x; if (!x) return -W_ENOMEM; x->h = h; x->ep = ep; return 0;
}
static void drop(struct ctx *x) { if (x->state) CALL(OP_FREE, x->id); x->state = 0; }
int API usb_submit_async(void *c, char *b, int n) {
  struct ctx *x = c; if (!x || n < 0 || n > (int)BR_MAX) return -W_EINVAL;
  if (x->ep & 0x80) return fail(-W_EINVAL, "asynchronous reads aren't implemented (DJIService doesn't use them)");
  drop(x); int r = call((struct br_req){OP_SUBMIT, ID(x->h), x->ep, 0, 0, n}, b, NULL, 0);
  if (r < 0) return fail(r, "usb_submit_async"); x->id = r; x->state = 1; return 0;
}
static int reap(struct ctx *x, int to, int cancel) { return x && x->state ? fail(CALL(OP_REAP, x->id, to, cancel), "usb_reap_async") : -W_EINVAL; }
int API usb_reap_async(void *c, int to) { return reap(c, to, 1); } /* cancels on timeout, as libusb-win32 does */
int API usb_reap_async_nocancel(void *c, int to) { return reap(c, to, 0); }
int API usb_cancel_async(void *c) { reap(c, 0, 1); return 0; }
int API usb_free_async(void **c) { if (!c || !*c) return -W_EINVAL; drop(*c); free(*c); *c = NULL; return 0; }

/* Not used by DJIService.exe. Exported so that anything else fails cleanly instead of at load. */
#define NO(n) int API n(void) { return fail(-W_EINVAL, #n " isn't implemented"); }
NO(usb_clear_halt) NO(usb_control_msg) NO(usb_get_descriptor) NO(usb_get_descriptor_by_endpoint) NO(usb_get_string)
NO(usb_get_string_simple) NO(usb_interrupt_read) NO(usb_interrupt_setup_async) NO(usb_interrupt_write)
NO(usb_isochronous_setup_async) NO(usb_reset) NO(usb_reset_ex) NO(usb_resetep) NO(usb_set_altinterface)
#define NOP(n) int API n(void) { return 0; }
NOP(usb_install_needs_restart_np)
NO(usb_install_driver_np) NO(usb_install_npA) NO(usb_install_npW) NO(usb_install_service_np)
NO(usb_touch_inf_file_np) NO(usb_uninstall_service_np)
#define RUN(n) void CALLBACK n(HWND w, HINSTANCE i, LPSTR s, int k) { (void)w; (void)i; (void)s; (void)k; }
RUN(usb_install_driver_np_rundll) RUN(usb_install_np_rundll) RUN(usb_install_service_np_rundll)
RUN(usb_touch_inf_file_np_rundll) RUN(usb_uninstall_service_np_rundll)
const void *API usb_get_version(void) { static const int v[8] = {1, 2, 6, 0, 1, 2, 6, 0}; return v; }
