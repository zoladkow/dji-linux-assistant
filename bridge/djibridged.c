/* Owns the DJI USB device through libusb-1.0 and serves libusb0_dji.dll. See README.md. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libusb.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "duml.h"
#include "proto.h"

#define VID 0x2ca3
#define MAXH 32
#define MAXX 256
static int fake, allow_upgrade;
static FILE *logf_;
static libusb_context *ctx;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, logmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv;

struct handle { int used, closing, refs, gone; uint32_t id; uint64_t client; libusb_device_handle *h; int iface; struct duml out; };
struct xfer { int used, done, busy; uint32_t id; uint64_t client; struct handle *h; struct libusb_transfer *t; int ret; };
static struct handle hs[MAXH];
static struct xfer xs[MAXX];
static struct { uint64_t client; int n; } cl[MAXH];
static uint32_t next_id;
/* fake device: what is written to OUT comes back on IN */
static volatile sig_atomic_t faddr = 1, fgone; /* SIGUSR1: unplug or replug; SIGUSR2: re-enumerate without a gap */
static void fsig(int s) { if (s == SIGUSR2 || fgone) faddr++; if (s == SIGUSR1) fgone = !fgone; }
static uint8_t fbuf[1 << 21]; static size_t flen;

static void lg(const char *f, ...) {
  struct timespec t; clock_gettime(CLOCK_REALTIME, &t); struct tm m; localtime_r(&t.tv_sec, &m);
  va_list a; pthread_mutex_lock(&logmu);
  fprintf(logf_, "%02d:%02d:%02d.%03ld ", m.tm_hour, m.tm_min, m.tm_sec, t.tv_nsec / 1000000);
  va_start(a, f); vfprintf(logf_, f, a); va_end(a); fputc('\n', logf_); fflush(logf_);
  pthread_mutex_unlock(&logmu);
}
struct seen { char s[1200]; int o, up; };
static void header(void *a, const uint8_t *p) {
  struct seen *k = a;
  if (k->o < 1000) k->o += sprintf(k->s + k->o, " [%02x>%02x #%04x t%02x %02x/%02x l%d]", p[4], p[5], p[6] | p[7] << 8, p[8], p[9], p[10], duml_len(p));
  if (duml_upgrade(p)) k->up = 1;
}
/* Logs the transfer and its DUML headers. Returns 1 if a frame is one of the known firmware upgrade commands.
 * d: where the stream is between two frames, or NULL to look at this transfer alone. */
static int traffic(const char *dir, struct duml *d, const uint8_t *p, int n) {
  struct seen k = {0}; struct duml one = {0};
  for (int i = 0; i < n && i < 48; i++) k.o += sprintf(k.s + k.o, "%02x", p[i]);
  if (n > 48) k.o += sprintf(k.s + k.o, "..");
  duml_feed(d ? d : &one, p, n, header, &k);
  lg("%s %d %s", dir, n, k.s);
  return k.up;
}
static int werr(int e) {
  switch (e) {
    case 0: return 0;
    case LIBUSB_ERROR_TIMEOUT: return -W_ETIMEDOUT;
    case LIBUSB_ERROR_BUSY: return -W_EBUSY;
    case LIBUSB_ERROR_NO_MEM: return -W_ENOMEM;
    case LIBUSB_ERROR_INVALID_PARAM: case LIBUSB_ERROR_NOT_FOUND: return -W_EINVAL;
    default: return -W_EIO;
  }
}
static int rd(int s, void *p, size_t n) { char *c = p; while (n) { ssize_t k = read(s, c, n); if (k < 0 && errno == EINTR) continue; if (k <= 0) return -1; c += k; n -= k; } return 0; }
static int wr(int s, const void *p, size_t n) { const char *c = p; while (n) { ssize_t k = send(s, c, n, MSG_NOSIGNAL); if (k < 0 && errno == EINTR) continue; if (k <= 0) return -1; c += k; n -= k; } return 0; }

static struct handle *hget(uint32_t id, uint64_t c) {
  struct handle *r = NULL; pthread_mutex_lock(&mu);
  for (int i = 0; i < MAXH; i++) if (hs[i].used && !hs[i].closing && hs[i].id == id && hs[i].client == c) { r = &hs[i]; r->refs++; }
  pthread_mutex_unlock(&mu); return r;
}
static void hput(struct handle *h) { pthread_mutex_lock(&mu); h->refs--; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); }

static void until(struct timespec *t, unsigned ms) { clock_gettime(CLOCK_MONOTONIC, t); t->tv_sec += ms / 1000; t->tv_nsec += ms % 1000 * 1000000L; if (t->tv_nsec >= 1000000000L) { t->tv_sec++; t->tv_nsec -= 1000000000L; } }
static void LIBUSB_CALL xdone(struct libusb_transfer *t) {
  struct xfer *x = t->user_data; pthread_mutex_lock(&mu);
  x->ret = t->status == LIBUSB_TRANSFER_COMPLETED ? t->actual_length
         : t->status == LIBUSB_TRANSFER_TIMED_OUT || t->status == LIBUSB_TRANSFER_CANCELLED ? -W_ETIMEDOUT : -W_EIO;
  if (x->ret < 0) memset(&x->h->out, 0, sizeof x->h->out); /* the app starts again with a new frame */
  if (x->ret < 0) lg("!! OUT transfer ended with status %d after %d of %d bytes", t->status, t->actual_length, t->length);
  x->done = 1; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu);
}
/* mu held. Cancels if it is still running, and waits for libusb to give the transfer back. */
static void xstop(struct xfer *x) {
  if (x->done) return;
  if (x->t) { libusb_cancel_transfer(x->t); while (!x->done) pthread_cond_wait(&cv, &mu); }
  else { x->ret = -W_ETIMEDOUT; x->done = 1; pthread_cond_broadcast(&cv); }
}
static void xfree(struct xfer *x) { /* mu held */
  xstop(x); while (x->busy) pthread_cond_wait(&cv, &mu);
  if (x->t) { free(x->t->buffer); libusb_free_transfer(x->t); }
  x->h->refs--; memset(x, 0, sizeof *x); pthread_cond_broadcast(&cv);
}
static struct xfer *xget(uint32_t id, uint64_t c) { for (int i = 0; i < MAXX; i++) if (xs[i].used == 2 && xs[i].id == id && xs[i].client == c) return &xs[i]; return NULL; }

static void hclose(struct handle *h) { /* mu held, h->closing set by the caller */
  for (int i = 0; i < MAXX; i++) if (xs[i].used == 2 && xs[i].h == h) { xs[i].used = 3; xfree(&xs[i]); }
  while (h->refs) pthread_cond_wait(&cv, &mu);
  if (h->h) { if (h->iface >= 0) libusb_release_interface(h->h, h->iface); libusb_close(h->h); }
  lg("closed handle %u", h->id); memset(h, 0, sizeof *h);
}
static int do_list(struct br_dev *o, int max) {
  if (fake) { static const uint8_t d[18] = {18,1,0x10,2,0,0,0,64,0xa3,0x2c,0x20,0,4,5,1,2,3,1}; if (fgone) return 0;
    for (int i = 0; i < 5; i++) { /* the N3's interfaces 3-7 */
      memset(&o[i], 0, sizeof *o); o[i].bus = 1; o[i].addr = faddr; memcpy(o[i].desc, d, 18);
      memcpy(o[i].conf, (uint8_t[]){9, 2, 32, 0, 1, 1, 0, 0x80, 250}, 9); memcpy(o[i].intf, (uint8_t[]){9, 4, 3 + i, 0, 2, 0xff, 0x43, 1, 0}, 9);
      memcpy(o[i].ep[0], (uint8_t[]){7, 5, 3 + i, 2, 0, 2, 0}, 7); memcpy(o[i].ep[1], (uint8_t[]){7, 5, 0x84 + i, 2, 0, 2, 0}, 7);
    }
    return 5;
  }
  libusb_device **l; int n = 0; ssize_t k = libusb_get_device_list(ctx, &l);
  for (ssize_t i = 0; i < k && n < max; i++) {
    struct libusb_device_descriptor d; if (libusb_get_device_descriptor(l[i], &d) || d.idVendor != VID) continue;
    struct libusb_config_descriptor *g; if (libusb_get_active_config_descriptor(l[i], &g)) continue;
    for (int k = 0; k < g->bNumInterfaces && n < max; k++) {
      const struct libusb_interface_descriptor *a = g->interface[k].altsetting;
      if (g->interface[k].num_altsetting != 1 || a->bInterfaceClass != 0xff || a->bInterfaceSubClass != 0x43 || a->bNumEndpoints > 4) continue;
      int len = 18 + 7 * a->bNumEndpoints; struct br_dev *q = &o[n++]; memset(q, 0, sizeof *q);
      q->bus = libusb_get_bus_number(l[i]); q->addr = libusb_get_device_address(l[i]); memcpy(q->desc, &d, 18);
      memcpy(q->conf, (uint8_t[]){9, 2, len, 0, 1, g->bConfigurationValue, 0, g->bmAttributes, g->MaxPower}, 9);
      memcpy(q->intf, (uint8_t[]){9, 4, a->bInterfaceNumber, 0, a->bNumEndpoints, 0xff, 0x43, a->bInterfaceProtocol, 0}, 9);
      for (int e = 0; e < a->bNumEndpoints; e++) { const struct libusb_endpoint_descriptor *p = &a->endpoint[e]; memcpy(q->ep[e], (uint8_t[]){7, 5, p->bEndpointAddress, p->bmAttributes, p->wMaxPacketSize & 255, p->wMaxPacketSize >> 8, p->bInterval}, 7); }
    }
    libusb_free_config_descriptor(g);
  }
  if (k >= 0) libusb_free_device_list(l, 1);
  return n;
}
static int do_open(uint32_t a, uint64_t c) {
  libusb_device_handle *u = NULL; int r = LIBUSB_ERROR_NO_DEVICE;
  if (fake) r = 0;
  else {
    libusb_device **l; ssize_t k = libusb_get_device_list(ctx, &l);
    for (ssize_t i = 0; i < k; i++) {
      struct libusb_device_descriptor d;
      if ((uint32_t)(libusb_get_bus_number(l[i]) << 8 | libusb_get_device_address(l[i])) == a && !libusb_get_device_descriptor(l[i], &d) && d.idVendor == VID) r = libusb_open(l[i], &u);
    }
    if (k >= 0) libusb_free_device_list(l, 1);
  }
  if (r) { lg("open %04x failed: %s", a, libusb_error_name(r)); return werr(r); }
  pthread_mutex_lock(&mu); int id = -W_ENOMEM;
  for (int i = 0; i < MAXH; i++) if (!hs[i].used) { hs[i] = (struct handle){.used = 1, .id = next_id++, .client = c, .h = u, .iface = -1}; id = hs[i].id; break; }
  pthread_mutex_unlock(&mu); if (id < 0 && u) libusb_close(u);
  lg("open %04x -> handle %d", a, id); return id;
}
static int do_read(struct handle *h, uint8_t ep, uint8_t *b, int n, unsigned to) {
  int got = 0, r = 0;
  if (fake) {
    struct timespec t; until(&t, to); pthread_mutex_lock(&mu);
    while (!flen && !r) r = pthread_cond_timedwait(&cv, &mu, &t);
    got = flen < (size_t)n ? (int)flen : n; memcpy(b, fbuf, got); memmove(fbuf, fbuf + got, flen - got); flen -= got; pthread_mutex_unlock(&mu);
    if (!got) return -W_ETIMEDOUT;
  } else {
    r = libusb_bulk_transfer(h->h, ep, b, n, &got, to);
    /* data that came before a timeout is data: dropping it would lose part of a reply */
    if (r && !got) { if (r != LIBUSB_ERROR_TIMEOUT && !(r == LIBUSB_ERROR_NO_DEVICE && h->gone++)) lg("!! IN %02x: %s", ep, libusb_error_name(r)); /* unplugged: once */ return werr(r); }
  }
  traffic("IN ", NULL, b, got); return got;
}
static int do_submit(struct handle *h, uint8_t ep, const uint8_t *b, int n, uint64_t c) {
  pthread_mutex_lock(&mu); /* the frames are followed in the order the writes are submitted in */
  int blocked = traffic("OUT", &h->out, b, n) && !allow_upgrade, r = 0;
  if (blocked) lg("!! BLOCKED a firmware upgrade command (start with --allow-upgrade to let it through)");
  struct xfer *x = NULL;
  for (int i = 0; i < MAXX && !x; i++) if (!xs[i].used) x = &xs[i];
  if (!x) { pthread_mutex_unlock(&mu); return -W_ENOMEM; }
  *x = (struct xfer){.used = 1, .id = next_id++, .client = c, .h = h}; h->refs++;
  if (fake || blocked) {
    if (fake && n >= 4 && !memcmp(b, "STAL", 4)) ; /* never completes */
    else { if (fake && !blocked && flen + n <= sizeof fbuf) { memcpy(fbuf + flen, b, n); flen += n; } x->ret = n; x->done = 1; pthread_cond_broadcast(&cv); }
  } else {
    uint8_t *k = malloc(n ? n : 1); x->t = libusb_alloc_transfer(0);
    if (!k || !x->t) r = LIBUSB_ERROR_NO_MEM; else { memcpy(k, b, n); libusb_fill_bulk_transfer(x->t, h->h, ep, k, n, xdone, x, 0); r = libusb_submit_transfer(x->t); }
    if (r) { memset(&h->out, 0, sizeof h->out); lg("!! OUT submit: %s", libusb_error_name(r)); free(k); libusb_free_transfer(x->t); h->refs--; memset(x, 0, sizeof *x); pthread_mutex_unlock(&mu); return werr(r); }
  }
  x->used = 2; r = x->id; pthread_mutex_unlock(&mu); return r;
}
static int do_reap(uint32_t id, unsigned to, int cancel, uint64_t c) {
  struct timespec t; until(&t, to); pthread_mutex_lock(&mu); int r;
  struct xfer *x = xget(id, c); if (!x) { pthread_mutex_unlock(&mu); return -W_EINVAL; }
  x->busy++; r = 0; while (!x->done && !r) r = pthread_cond_timedwait(&cv, &mu, &t);
  if (!x->done && cancel) { lg("!! OUT not finished in %u ms, cancelled", to); xstop(x); }
  r = x->done ? x->ret : -W_ETIMEDOUT;
  x->busy--; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); return r;
}
static void do_free(uint32_t id, uint64_t c) { pthread_mutex_lock(&mu); struct xfer *x = xget(id, c); if (x) { x->used = 3; xfree(x); } pthread_mutex_unlock(&mu); }

static void *serve(void *arg) {
  int s = (int)(intptr_t)arg, one = 1; struct br_hello hi; struct br_req q; uint8_t *b = malloc(BR_MAX), *o = malloc(BR_MAX);
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
  if (!b || !o || rd(s, &hi, sizeof hi) || memcmp(hi.magic, BR_MAGIC, 8)) { lg("refused a connection that isn't ours"); goto out; }
  pthread_mutex_lock(&mu); int k = -1;
  for (int i = 0; i < MAXH; i++) if (cl[i].n && cl[i].client == hi.client) k = i;
  for (int i = 0; i < MAXH && k < 0; i++) if (!cl[i].n) { k = i; cl[i].client = hi.client; }
  if (k >= 0) cl[k].n++;
  pthread_mutex_unlock(&mu); if (k < 0) goto out;
  uint64_t c = hi.client;
  while (!rd(s, &q, sizeof q) && q.len <= BR_MAX && !rd(s, b, q.len)) {
    struct br_rsp r = {-W_EINVAL, 0}; struct handle *h = NULL;
    if (q.op == OP_LIST) { r.ret = do_list((void *)o, 32); r.len = r.ret * sizeof(struct br_dev); }
    else if (q.op == OP_OPEN) r.ret = do_open(q.a, c);
    else if (q.op == OP_REAP) r.ret = do_reap(q.a, q.b, q.c, c);
    else if (q.op == OP_FREE) { do_free(q.a, c); r.ret = 0; }
    else if (q.op == OP_CLOSE) {
      pthread_mutex_lock(&mu);
      for (int i = 0; i < MAXH; i++) if (hs[i].used && !hs[i].closing && hs[i].id == q.a && hs[i].client == c) { hs[i].closing = 1; hclose(&hs[i]); r.ret = 0; }
      pthread_mutex_unlock(&mu);
    } else if ((h = hget(q.a, c))) {
      if (q.op == OP_CLAIM) { r.ret = fake ? 0 : werr(libusb_claim_interface(h->h, q.b)); if (!r.ret) h->iface = q.b; lg("claim interface %u -> %d", q.b, r.ret); }
      else if (q.op == OP_RELEASE) { r.ret = fake ? 0 : werr(libusb_release_interface(h->h, q.b)); h->iface = -1; lg("release interface %u -> %d", q.b, r.ret); }
      else if (q.op == OP_READ && q.c <= BR_MAX) { r.ret = do_read(h, q.b, o, q.c, q.d && q.d < 5000 ? q.d : 5000); if (r.ret > 0) r.len = r.ret; }
      else if (q.op == OP_SUBMIT) r.ret = do_submit(h, q.b, b, q.len, c);
      else if (q.op == OP_WRITE) { int x = do_submit(h, q.b, b, q.len, c); r.ret = x < 0 ? x : do_reap(x, q.d ? q.d : 5000, 1, c); if (x >= 0) do_free(x, c); }
      hput(h);
    } else r.ret = -W_EIO; /* unknown handle: we were restarted, or it was closed */
    if (wr(s, &r, sizeof r) || (r.len && wr(s, o, r.len))) break;
  }
  pthread_mutex_lock(&mu);
  if (!--cl[k].n) { for (int i = 0; i < MAXH; i++) if (hs[i].used && !hs[i].closing && hs[i].client == c) { hs[i].closing = 1; hclose(&hs[i]); } lg("client gone"); }
  pthread_mutex_unlock(&mu);
out: free(b); free(o); close(s); return NULL;
}
static void *events(void *a) { (void)a; for (;;) libusb_handle_events(ctx); return NULL; }

int main(int c, char **v) {
  const char *lp = NULL; int port = BR_PORT, one = 1;
  for (int i = 1; i < c; i++) {
    if (!strcmp(v[i], "--fake")) fake = 1; else if (!strcmp(v[i], "--allow-upgrade")) allow_upgrade = 1;
    else if (!strcmp(v[i], "--log") && i + 1 < c) lp = v[++i]; else if (!strcmp(v[i], "--port") && i + 1 < c) port = atoi(v[++i]);
    else { fprintf(stderr, "usage: djibridged [--log FILE] [--port N] [--fake] [--allow-upgrade]\n"); return 2; }
  }
  umask(077); logf_ = lp ? fopen(lp, "a") : stderr; if (!logf_) { perror(lp); return 1; }
  pthread_condattr_t ca; pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC); pthread_cond_init(&cv, &ca);
  next_id = 1 + (uint32_t)time(NULL) % 100000 * 1000; /* an old client's handles must not match after a restart */
  pthread_t t;
  if (fake) { signal(SIGUSR1, fsig); signal(SIGUSR2, fsig); }
  if (!fake) { int r = libusb_init(&ctx); if (r) { fprintf(stderr, "libusb: %s\n", libusb_error_name(r)); return 1; } pthread_create(&t, NULL, events, NULL); }
  int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  if (bind(s, (void *)&a, sizeof a) || listen(s, 16)) { perror("listen"); return 1; }
  lg("djibridged on 127.0.0.1:%d%s%s", port, fake ? " FAKE DEVICE" : "", allow_upgrade ? " UPGRADE COMMANDS ALLOWED" : ", upgrade commands blocked");
  for (;;) { int k = accept4(s, NULL, NULL, SOCK_CLOEXEC); if (k >= 0 && !pthread_create(&t, NULL, serve, (void *)(intptr_t)k)) pthread_detach(t); else if (k >= 0) close(k); }
}
