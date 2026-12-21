/*
 * Two preload libraries for test_native_driver.sh, from one source:
 *
 *   -DFAKE_DEVICE  the SPI device. open() of its path gives a plain file, and
 *                  each transfer records what was sent and "receives" a
 *                  scripted page.
 *   -DFAKE_SHIM    the shim's place in the stack: its REAL hooks
 *                  (src/lib/schwung_spi_lib.c, linked in) with callbacks that
 *                  check what the host handed over and then write a mix into
 *                  the page, as the shim does.
 *
 * Preloaded shim first, device second, so the shim's dlsym(RTLD_NEXT) finds the
 * device exactly where it finds libc on the Move.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "lib/schwung_spi_lib.h"

static void say(const char *fmt, ...)
{
    FILE *f = fopen(getenv("FAKE_LOG"), "a");
    if (!f) return;
    va_list ap; va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static int env_int(const char *name) { const char *v = getenv(name); return v ? atoi(v) : 0; }

#ifdef FAKE_DEVICE
static int dev_fd = -1;
static uint8_t *dev_page;
static int frames, busy_seen;

int open(const char *path, int flags, ...)
{
    static int (*next)(const char *, int, ...);
    if (!next) next = dlsym(RTLD_NEXT, "open");
    mode_t mode = 0;
    if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }
    if (strcmp(path, SCHWUNG_SPI_DEVICE) != 0) return next(path, flags, mode);
    if (busy_seen < env_int("FAKE_BUSY")) { busy_seen++; errno = EBUSY; return -1; }
    say("open busy=%d\n", busy_seen);
    dev_fd = next(getenv("FAKE_PAGE"), O_RDWR);
    return dev_fd;
}

void *mmap(void *a, size_t len, int prot, int flags, int fd, off_t off)
{
    static void *(*next)(void *, size_t, int, int, int, off_t);
    if (!next) next = dlsym(RTLD_NEXT, "mmap");
    void *r = next(a, len, prot, flags, fd, off);
    if (fd >= 0 && fd == dev_fd) dev_page = r;
    return r;
}

/* One power report in MIDI_IN, or an empty one. */
static void receive(int flags)
{
    uint8_t *in = dev_page + SCHWUNG_OFF_IN_MIDI;
    memset(in, 0, 248);
    if (flags < 0) return;
    const uint8_t p[4][4] = { { 4, 0xF0, 0, 0x21 }, { 4, 0x1D, 1, 1 }, { 4, 0x3A, (uint8_t)flags, 77 }, { 6, 0, 0xF7, 0 } };
    for (int i = 0; i < 4; i++) memcpy(in + i * 8, p[i], 4);
}

int ioctl(int fd, unsigned long req, ...)
{
    static int (*next)(int, unsigned long, ...);
    if (!next) next = dlsym(RTLD_NEXT, "ioctl");
    va_list ap; va_start(ap, req); unsigned long arg = va_arg(ap, unsigned long); va_end(ap);
    if (fd != dev_fd) return next(fd, req, arg);
    if (req == SCHWUNG_IOCTL_SET_SPEED) { say("speed %lu\n", arg); return 0; }
    if (req != SCHWUNG_IOCTL_WAIT_SEND_SIZE) { say("unexpected ioctl %lu\n", req); return 0; }
    if (env_int("FAKE_DEAD")) { frames++; errno = EIO; return -1; }
    if (frames == 0) say("first %lu %02x %02x\n", arg, dev_page[0], dev_page[1]);
    usleep(1000);
    frames++;
    if (frames == 50) receive(0x20);          /* a battery report */
    else if (frames == 100) receive(0x28);    /* the button goes down ... */
    else if (frames == 900) receive(0x20);    /* ... and up */
    else receive(-1);
    if (frames == 1500) say("ready\n");
    return 0;
}
#endif

#ifdef FAKE_SHIM
static int n;

static void pre(void *ctx, uint8_t *page, int size)
{
    (void)ctx; (void)size;
    static const uint8_t ack[12] = { 4, 0xF0, 0, 0x21, 4, 0x1D, 1, 1, 7, 0x39, 2, 0xF7 };
    static int dirty_midi, dirty_audio;
    int from = 0;
    if (n == 0) from = 4;                                          /* the reset */
    else if (!memcmp(page, ack, 12)) { from = 12; say("ack %d\n", n); }
    for (int i = from; i < 80; i++) if (page[i] && !dirty_midi++) say("midi left over in frame %d\n", n);
    for (int i = 256; i < 768; i++) if (page[i] && !dirty_audio++) say("audio left over in frame %d\n", n);
    if (n == 10 && page[84] != 0x5A) say("display page was touched\n");
    memset(page + 12, 0x90, 68);
    memset(page + 256, 0x40, 512);
    memset(page + 84, 0x5A, 172);
    n++;
}

__attribute__((constructor)) static void init(void)
{
    say("symbol %s\n", dlsym(RTLD_DEFAULT, "dbx_native_driver") ? "yes" : "no");
    say("name %s\n", program_invocation_short_name);
    schwung_spi_set_callbacks(schwung_spi_init(), pre, NULL, NULL);
}
#endif
