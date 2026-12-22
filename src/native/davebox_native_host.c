/*
 * davebox-native-host — the program a native session runs instead of Move.
 *
 * dAVEBOx SA is a library (the shim) preloaded into the process that owns the
 * hardware. With Move, that process is MoveOriginal. Without it, it is this:
 * open the SPI device, keep the transfers going, and nothing else. Everything
 * heard and seen comes from the shim's callbacks around each transfer, exactly
 * as in a Move session, so there is one host to maintain and not two.
 *
 * It is installed as a file NAMED MoveOriginal in our own directory
 * (davebox-heal does that): the launcher, the relaunch path and the shim's
 * stack cap all find the host process by that name.
 *
 * What Move did for the hardware and nobody else does:
 *   - the transfer clock itself, on a FIFO 70 thread, unpinned as Move's is
 *     (a pinned thread would hand its one core to every thread a module makes);
 *   - an empty outgoing page each frame. The shim ADDS to what the host wrote;
 *     a page nobody clears feeds last frame's mix back into the next one;
 *   - the MIDI system reset that ends the hardware's power-on light show;
 *   - the answer to every power report, without which the power button dies.
 *
 * The hooks in schwung_spi_lib.c match open(), mmap() and ioctl() on this
 * device by name, so those three calls must stay plain libc calls. The closing
 * frames are deliberately raw system calls, to get past them.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "host/native_host.h"
#include "host/shim_thread.h"
#include "lib/schwung_spi_lib.h"

#define SPI_IOC(nr)       _IOC(_IOC_NONE, 0, (nr), 0)
#define SPI_FRAME_BYTES   0x300                 /* what Move passes            */
#define OUT_MIDI_BYTES    (SCHWUNG_MIDI_OUT_MAX * 4)
#define OUT_AUDIO_BYTES   (SCHWUNG_AUDIO_FRAMES * 4)
#define IN_MIDI_BYTES     (SCHWUNG_MIDI_IN_MAX * 8)

#define SPI_THREAD_PRIO   70
#define OPEN_TRIES        30                    /* x 100 ms: the last host may
                                                 * still be letting go         */
#define MAX_ERRORS        1000                  /* x 1 ms, in a row            */
#define CLOSING_FRAMES    16
#define STOP_WAIT_S       1

/* The shim looks this up in the running program: see native_host.h. */
__attribute__((visibility("default"), used)) const int dbx_native_driver = 1;

static int g_fd = -1;
static uint8_t *g_map;
static atomic_int g_stop;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static int open_spi(void)
{
    for (int i = 0; ; i++) {
        g_fd = open(SCHWUNG_SPI_DEVICE, O_RDWR | O_CLOEXEC);
        if (g_fd >= 0) break;
        if (errno != EBUSY || i + 1 >= OPEN_TRIES) {
            fprintf(stderr, "native host: cannot open %s: %s\n", SCHWUNG_SPI_DEVICE, strerror(errno));
            return -1;
        }
        sleep_ms(100);
    }
    void *m = mmap(NULL, SCHWUNG_PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, g_fd, 0);
    if (m == MAP_FAILED) {
        fprintf(stderr, "native host: cannot map %s: %s\n", SCHWUNG_SPI_DEVICE, strerror(errno));
        return -1;
    }
    g_map = m;
    memset(g_map, 0, SCHWUNG_PAGE_SIZE);
    if (ioctl(g_fd, SPI_IOC(SCHWUNG_IOCTL_SET_SPEED), (unsigned long)SCHWUNG_SPI_FREQ) != 0)
        fprintf(stderr, "native host: cannot set the SPI speed: %s\n", strerror(errno));
    return 0;
}

static void clear_outgoing(void)
{
    memset(g_map + SCHWUNG_OFF_OUT_MIDI, 0, OUT_MIDI_BYTES);
    memset(g_map + SCHWUNG_OFF_OUT_AUDIO, 0, OUT_AUDIO_BYTES);
}

/* End on silence. The transfers stop dead when this process goes, and the last
 * block sent is whatever the shim last mixed. Going round the hooks is the
 * point: through them the shim would mix into these frames too. The display
 * status stays 0, so the panel keeps the last screen until the next host
 * draws. Best effort: a device that refuses a second mapping just stops. */
static void send_silence(void)
{
#if defined(__linux__) && defined(SYS_mmap)
    void *hw = (void *)syscall(SYS_mmap, NULL, (size_t)SCHWUNG_PAGE_SIZE,
                               PROT_READ | PROT_WRITE, MAP_SHARED, g_fd, 0L);
    if (hw == MAP_FAILED) return;
    for (int i = 0; i < CLOSING_FRAMES; i++) {
        memset(hw, 0, SCHWUNG_OFF_IN_BASE);
        if (syscall(SYS_ioctl, g_fd, (unsigned long)SPI_IOC(SCHWUNG_IOCTL_WAIT_SEND_SIZE),
                    (unsigned long)SPI_FRAME_BYTES) != 0) break;
    }
#endif
}

/* Runs at FIFO 70. No logging, no file I/O, no allocation in the loop: only
 * the two ways out of it print. */
static void *spi_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "Audio_Main/SPI");
    struct sched_param sp = { .sched_priority = SPI_THREAD_PRIO };
    int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (rc != 0) fprintf(stderr, "native host: audio thread is not real-time: %s\n", strerror(rc));

    native_power_t power = { 0 };
    native_ack_t ack = { 0 };
    int errors = 0;

    /* A MIDI system reset ends the hardware's power-on light show. */
    g_map[SCHWUNG_OFF_OUT_MIDI] = 0x0F;
    g_map[SCHWUNG_OFF_OUT_MIDI + 1] = 0xFF;

    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        if (ioctl(g_fd, SPI_IOC(SCHWUNG_IOCTL_WAIT_SEND_SIZE), (unsigned long)SPI_FRAME_BYTES) != 0) {
            /* The transfer is also the clock: without one this would spin at
             * FIFO 70 and starve the box. */
            if (++errors >= MAX_ERRORS) {
                fprintf(stderr, "native host: %d SPI transfers failed in a row (%s) - giving up\n",
                        errors, strerror(errno));
                _exit(1);
            }
            clear_outgoing();
            sleep_ms(1);
            continue;
        }
        errors = 0;
        clear_outgoing();
        int fed = native_power_feed(&power, g_map + SCHWUNG_OFF_IN_MIDI, IN_MIDI_BYTES);
        if (native_ack_due(&ack, fed, power.flags, now_ms()))
            memcpy(g_map + SCHWUNG_OFF_OUT_MIDI, native_power_ack, NATIVE_POWER_ACK_BYTES);
    }
    send_silence();
    return NULL;
}

int main(void)
{
    /* Before any thread of ours exists: every one inherits this mask, so a
     * shutdown request can only ever reach the sigwait below. */
    sigset_t stop_signals;
    shim_host_signal_set(&stop_signals);
    pthread_sigmask(SIG_BLOCK, &stop_signals, NULL);

    /* Before the audio thread exists: locking faults in every page under the
     * process's memory lock, which would stall it. */
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        fprintf(stderr, "native host: memory is not locked: %s\n", strerror(errno));

    if (open_spi() != 0) return 1;

    pthread_t audio;
    int rc = pthread_create(&audio, NULL, spi_thread, NULL);
    if (rc == EAGAIN) {
        /* Under a small memory-lock limit the lock above fits, and the new
         * thread's stack, which it covers too, does not. (The Move sets no
         * limit.) Unlocked audio beats none. */
        fprintf(stderr, "native host: memory is not locked: the limit is too small\n");
        munlockall();
        rc = pthread_create(&audio, NULL, spi_thread, NULL);
    }
    if (rc != 0) {
        fprintf(stderr, "native host: cannot start the audio thread: %s\n", strerror(rc));
        return 1;
    }
    fprintf(stderr, "native host: running without Move (pid %d)\n", (int)getpid());

    int sig = 0;
    while (sigwait(&stop_signals, &sig) != 0) { }
    fprintf(stderr, "native host: signal %d, stopping\n", sig);
    atomic_store_explicit(&g_stop, 1, memory_order_relaxed);

    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += STOP_WAIT_S;
    if (pthread_timedjoin_np(audio, NULL, &until) != 0)
        fprintf(stderr, "native host: the audio thread did not stop in %d s\n", STOP_WAIT_S);

    /* _exit, not exit: the shim's threads are still running, and tearing the
     * process down around them is how a clean stop becomes a crash. */
    _exit(0);
}
