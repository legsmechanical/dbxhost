/*
 * link_subscriber.cpp — Link Audio subscriber + publisher bridge
 *
 * Subscriber side:
 *   Uses the Ableton Link SDK's LinkAudioSource to subscribe to Move's
 *   per-track audio channels. This triggers Move to stream audio via
 *   chnnlsv, which the shim's sendto() hook intercepts.
 *
 * Publisher side:
 *   Reads per-slot shadow audio from shared memory (written by the shim)
 *   and publishes it to the Link session via LinkAudioSink. This makes
 *   shadow slot audio visible to Live as Link Audio channels.
 *
 * Running as a standalone process (not inside Move's LD_PRELOAD shim)
 * avoids the hook conflicts that caused SIGSEGV in the in-shim approach.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <ableton/LinkAudio.hpp>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/* Shared memory layout for publisher audio */
extern "C" {
#include "link_move_peer.h"
#include "link_audio.h"
#include "link_audio_reorder.h"
}

#include "unified_log.h"

static std::atomic<bool> g_running{true};

#define LINK_SUB_LOG_SOURCE "link_subscriber"

/* Channel IDs discovered via callback — processed in main loop */
struct PendingChannel {
    ableton::ChannelId id;
    std::string peerName;
    std::string name;
};
static std::mutex g_pending_mu;
static std::vector<PendingChannel> g_pending_channels;
static std::atomic<bool> g_channels_changed{false};

static std::atomic<uint64_t> g_buffers_received{0};
static std::atomic<uint64_t> g_buffers_published{0};

static void signal_handler(int sig)
{
    /* Use write() — async-signal-safe, unlike printf() */
    const char *msg = "link-subscriber: caught signal\n";
    switch (sig) {
        case SIGSEGV: msg = "link-subscriber: SIGSEGV\n"; break;
        case SIGBUS:  msg = "link-subscriber: SIGBUS\n"; break;
        case SIGABRT: msg = "link-subscriber: SIGABRT\n"; break;
        case SIGTERM: msg = "link-subscriber: SIGTERM\n"; break;
        case SIGINT:  msg = "link-subscriber: SIGINT\n"; break;
    }
    (void)write(STDOUT_FILENO, msg, strlen(msg));

    if (sig == SIGSEGV || sig == SIGBUS || sig == SIGABRT) {
        _exit(128 + sig);
    }
    g_running = false;
}

static bool is_link_audio_enabled()
{
    std::ifstream f("/data/UserData/schwung/config/features.json");
    if (!f.is_open()) return false;
    std::string content((std::istreambuf_iterator<char>(f)),
                         std::istreambuf_iterator<char>());
    auto pos = content.find("\"link_audio_enabled\"");
    if (pos == std::string::npos) return false;
    auto colon = content.find(':', pos);
    if (colon == std::string::npos) return false;
    auto nl = content.find('\n', colon);
    return content.find("true", colon) < nl;
}

/* Open the publisher shared memory segment (created by shim) */
static link_audio_pub_shm_t *open_pub_shm()
{
    int fd = shm_open(SHM_LINK_AUDIO_PUB, O_RDWR, 0666);
    if (fd < 0) return nullptr;

    /* ⚠ SIZE FIRST, before the mmap is ever dereferenced.
     *
     * The version field below cannot catch the failure that actually threatens
     * us here: a stale segment from a build with FEWER slots carries the same
     * version number, because the version stamps the struct's semantics and not
     * its length. Mapping sizeof(new) over a shorter file succeeds — mmap does
     * not fail — and the first read past the file's end is SIGBUS, or worse,
     * garbage interpreted as audio. Comparing the file's real length to what we
     * are about to map is the check that scales with the slot count for free. */
    struct stat st;
    if (fstat(fd, &st) != 0 || (size_t)st.st_size < sizeof(link_audio_pub_shm_t)) {
        fprintf(stderr, "link-subscriber: pub SHM too small "
                        "(%lld bytes, need %zu) — stale segment from a different "
                        "slot count?\n",
                (long long)(st.st_size), sizeof(link_audio_pub_shm_t));
        close(fd);
        return nullptr;
    }

    auto *shm = (link_audio_pub_shm_t *)mmap(nullptr,
        sizeof(link_audio_pub_shm_t),
        PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);

    if (shm == MAP_FAILED) return nullptr;
    /* Magic AND version, matching the `in` segment below.
     *
     * ⚠ The pub segment's SIZE derives from LINK_AUDIO_SHADOW_CHANNELS, so it
     * grows whenever the slot count does. Checking only `magic` meant a stale
     * segment left in /dev/shm by an earlier build — a routine occurrence on
     * this device, which is why there is a clean-restart script that rm's them —
     * would be mapped at the NEW size over an OLD, smaller file, and read past
     * its end as audio. This is a READER: it cannot re-initialise the segment
     * (the shim owns creation), so a mismatch must refuse rather than repair. */
    if (shm->magic != LINK_AUDIO_PUB_SHM_MAGIC ||
        shm->version != LINK_AUDIO_PUB_SHM_VERSION) {
        fprintf(stderr, "link-subscriber: pub SHM rejected "
                        "(magic=0x%08x version=%u, want 0x%08x/%u) — stale segment?\n",
                (unsigned)shm->magic, (unsigned)shm->version,
                (unsigned)LINK_AUDIO_PUB_SHM_MAGIC, (unsigned)LINK_AUDIO_PUB_SHM_VERSION);
        munmap(shm, sizeof(link_audio_pub_shm_t));
        return nullptr;
    }

    return shm;
}

/* ---- write one packet into the slot's ring, in sequence order -----------
 * Called by link_audio_reorder.h's push, 0-2 times per received buffer, on
 * Link's audio thread. MUST stay realtime-safe: lock-free ring writes and
 * atomics only. */
static link_audio_in_shm_t *g_in_shm_for_emit;
static la_reorder_t g_reorder[LINK_AUDIO_IN_SLOT_COUNT];

static void la_ring_emit(void *ctx, const int16_t *samples, size_t num_frames)
{
    const int slot_idx = (int)(intptr_t)ctx;
    link_audio_in_shm_t *shm = g_in_shm_for_emit;
    if (!shm) return;

    link_audio_in_slot_t *slot = &shm->slots[slot_idx];
    const uint32_t to_copy = (uint32_t)(num_frames * 2);   /* samples, stereo */
    uint32_t wp = slot->write_pos;
    uint32_t rp = __atomic_load_n(&slot->read_pos, __ATOMIC_ACQUIRE);
    /* Producer telemetry: count overwrites of un-read data. Diagnostic only;
     * we still write (matches pre-v2 behavior). */
    uint32_t pending = wp - rp;
    if (pending + to_copy > LINK_AUDIO_IN_RING_SAMPLES) {
        __atomic_fetch_add(&slot->would_overrun_count, 1, __ATOMIC_RELAXED);
    }
    /* Use a volatile pointer + explicit memory fence. The non-volatile ring[]
     * array is otherwise "unobservable" in this TU, so the compiler can (and
     * does, with -O3) elide the stores as dead. */
    volatile int16_t *ring = slot->ring;
    for (uint32_t i = 0; i < to_copy; ++i) {
        ring[(wp + i) & LINK_AUDIO_IN_RING_MASK] = samples[i];
    }
    __sync_synchronize();
    __atomic_store_n(&slot->write_pos, wp + to_copy, __ATOMIC_RELEASE);
    __atomic_store_n(&slot->active, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&slot->produced_count, 1, __ATOMIC_RELAXED);
    uint32_t nframes_u32 = (uint32_t)num_frames;
    uint32_t prev_max = __atomic_load_n(&slot->max_frames_seen, __ATOMIC_RELAXED);
    if (nframes_u32 > prev_max) {
        __atomic_store_n(&slot->max_frames_seen, nframes_u32, __ATOMIC_RELAXED);
    }
}

/* Create (or open if already existing) the Move->shim audio SHM segment.
 * Written by the link-subscriber source callback (future Phase 2.x task),
 * read by the shim to mix Move audio into shadow output. */
static link_audio_in_shm_t *open_or_create_in_shm()
{
    int fd = shm_open(SHM_LINK_AUDIO_IN, O_CREAT | O_RDWR, 0666);
    if (fd < 0) return nullptr;
    if (ftruncate(fd, sizeof(link_audio_in_shm_t)) < 0) { close(fd); return nullptr; }
    auto *shm = (link_audio_in_shm_t *)mmap(nullptr, sizeof(link_audio_in_shm_t),
        PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (shm == MAP_FAILED) return nullptr;
    /* Re-init on EITHER a missing magic (fresh segment) OR a stale version
     * (previous sidecar left a different layout). Without the version
     * check, a shim upgrade that added fields would leave the old segment
     * intact and the new shim would refuse to attach. */
    if (shm->magic != LINK_AUDIO_IN_SHM_MAGIC ||
        shm->version != LINK_AUDIO_IN_SHM_VERSION) {
        memset(shm, 0, sizeof(*shm));
        shm->magic = LINK_AUDIO_IN_SHM_MAGIC;
        shm->version = LINK_AUDIO_IN_SHM_VERSION;
    }
    return shm;
}

/* Per-slot publisher state */
struct SlotPublisher {
    ableton::LinkAudioSink *sink = nullptr;
    uint32_t last_read_pos = 0;
    bool was_active = false;
};

int main()
{
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGINT, signal_handler);
    std::signal(SIGSEGV, signal_handler);
    std::signal(SIGBUS, signal_handler);
    std::signal(SIGABRT, signal_handler);

    unified_log_init();

    if (!is_link_audio_enabled()) {
        unified_log_shutdown();
        return 0;
    }

    LOG_INFO(LINK_SUB_LOG_SOURCE, "starting");

    /* Read last-known session tempo. Written by our own setTempoCallback so
     * each subsequent launch reuses the tempo that was last agreed upon,
     * avoiding a default-120 proposal that would hijack the session if we
     * happen to win the Link session-merge. */
    const char *LAST_TEMPO_PATH = "/data/UserData/schwung/last-tempo";
    double initial_tempo = 120.0;
    {
        FILE *fp = fopen(LAST_TEMPO_PATH, "r");
        if (fp) {
            double t = 0.0;
            if (fscanf(fp, "%lf", &t) == 1 && t >= 20.0 && t <= 999.0) {
                initial_tempo = t;
                printf("link-subscriber: using last-known tempo %.2f BPM\n", t);
            }
            fclose(fp);
        }
        if (initial_tempo == 120.0) {
            printf("link-subscriber: no last-known tempo, defaulting to 120.0 BPM\n");
        }
    }

    /* Join Link session and enable audio */
    ableton::LinkAudio link(initial_tempo, "Schwung");
    link.setTempoCallback([LAST_TEMPO_PATH](double bpm) {
        /* Persist each session-tempo change so the next subscriber launch
         * inherits it. Link fires this on our own thread (non-RT).
         * Write-then-rename so a crash mid-write can't leave a
         * half-written number that fails the fscanf validation on the
         * next launch. */
        std::string tmp = std::string(LAST_TEMPO_PATH) + ".tmp";
        FILE *fp = fopen(tmp.c_str(), "w");
        if (fp) {
            fprintf(fp, "%.4f\n", bpm);
            fclose(fp);
            (void)rename(tmp.c_str(), LAST_TEMPO_PATH);
        }
    });
    link.enable(true);
    link.enableLinkAudio(true);

    printf("link-subscriber: Link session joined\n");

    /* Create Move->shim audio SHM segment. No consumers yet — Phase 2.x will
     * teach the source callback to write samples into this ring. */
    link_audio_in_shm_t *in_shm = open_or_create_in_shm();
    if (in_shm) {
        LOG_INFO(LINK_SUB_LOG_SOURCE, "in shm opened/created");
    } else {
        LOG_ERROR(LINK_SUB_LOG_SOURCE, "failed to open/create in shm: errno=%d", errno);
    }
    (void)in_shm; /* Phase 2.x will consume this */

    /* Create a dummy sink so that our PeerAnnouncements include at least one
     * channel.  Move's Sink handler looks up ChannelRequest.peerId in
     * mPeerSendHandlers, which is only populated when a PeerAnnouncement
     * with channels is received.  Without this, forPeer() returns nullopt
     * and audio is silently never sent. */
    ableton::LinkAudioSink dummySink(link, "Schwung-Ack", 256);
    LOG_INFO(LINK_SUB_LOG_SOURCE, "dummy sink created (triggers peer announcement)");

    /* Publisher sinks for shadow slots (4 per-track + 1 master) */
    SlotPublisher slots[LINK_AUDIO_PUB_SLOT_COUNT];

    /* Callback records channel IDs — source creation deferred to main loop */
    link.setChannelsChangedCallback([&]() {
        auto channels = link.channels();
        /* Which peer is THIS device's Move: matched against the hostname,
         * never a fixed name -- a Move with any other hostname announces
         * under another name, and a second Move on the network must not be
         * taken for ours (link_move_peer.h). Read per event, because renaming
         * the Move renames its peer live. Our own peer ("Schwung") is never a
         * candidate. */
        char host[96] = "";
        if (gethostname(host, sizeof(host) - 1) != 0) host[0] = '\0';
        std::vector<const char *> peer_names, chan_names;
        for (const auto& ch : channels) {
            if (ch.peerName == "Schwung") continue;
            peer_names.push_back(ch.peerName.c_str());
            chan_names.push_back(ch.name.c_str());
        }
        int pick = lmp_choose_peer(peer_names.data(), chan_names.data(),
                                   (int)peer_names.size(), host);
        std::string move_peer = pick >= 0 ? peer_names[pick] : "";
        std::lock_guard<std::mutex> lock(g_pending_mu);
        g_pending_channels.clear();
        for (const auto& ch : channels) {
            if (!move_peer.empty() && ch.peerName == move_peer) {
                g_pending_channels.push_back({ch.id, ch.peerName, ch.name});
            }
        }
        g_channels_changed = true;
        LOG_INFO(LINK_SUB_LOG_SOURCE,
                 "discovered %zu Move channels (peer \"%s\", host \"%s\", %zu peers' channels seen)",
                 g_pending_channels.size(), move_peer.c_str(), host, peer_names.size());
    });

    LOG_INFO(LINK_SUB_LOG_SOURCE, "waiting for channel discovery...");

    /* Active sources — managed in main loop only */
    std::vector<ableton::LinkAudioSource> sources;

    /* Try to open publisher shared memory */
    link_audio_pub_shm_t *pub_shm = nullptr;
    int pub_shm_retries = 0;

    /* Whether the last subscription pass took Move's per-track channels
     * (-1 = no pass yet). Compared every tick with the shim's move_in_wanted
     * so a routing change re-runs the pass over the channels already known. */
    int move_in_subscribed = -1;

    uint64_t last_rx_count = 0;
    uint64_t last_tx_count = 0;
    int tick = 0;

    /* Tempo override protocol: shim/UI writes desired BPM to this file on set
     * change; we pick it up here and propose it to the session — but only when
     * numPeers() == 1 (Move alone), so we never clobber collaboration. */
    const char *DESIRED_TEMPO_PATH = "/data/UserData/schwung/desired-tempo";
    /* Seed with the file's current mtime so a leftover from a previous session
     * (only rewritten on set-switch, not on in-set tempo edits) doesn't replay
     * and clobber the freshly-loaded last-tempo on boot. */
    time_t last_desired_mtime = 0;
    {
        struct stat st;
        if (stat(DESIRED_TEMPO_PATH, &st) == 0) last_desired_mtime = st.st_mtime;
    }

    auto try_open_pub_shm = [&]() {
        pub_shm = open_pub_shm();
        pub_shm_retries++;
        if (pub_shm) {
            LOG_INFO(LINK_SUB_LOG_SOURCE, "publisher shm opened");
            /* Sync read positions to current write positions */
            for (int i = 0; i < LINK_AUDIO_PUB_SLOT_COUNT; i++) {
                slots[i].last_read_pos = pub_shm->slots[i].write_pos;
            }
        }
    };
    /* Once now, before the first subscription pass: the shim creates the
     * segment long before it launches us, and the pass reads move_in_wanted
     * from it. Left to the ~1 s retry, the first pass ran without it, took
     * Move's tracks by default, and in publish-only mode Live saw every
     * Schwung-N appear and the idle ones vanish a second later. */
    try_open_pub_shm();

    while (g_running) {
        /* Use a shorter sleep to poll the publisher shm more frequently.
         * The shim writes at ~344 Hz (every ~2.9ms). We poll at ~100 Hz
         * which means ~3 render blocks accumulate between polls.
         * The SDK handles the 128→125 repacketing internally. */
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        tick++;

        /* Poll for tempo-override requests (set-change on device). */
        {
            struct stat st;
            if (stat(DESIRED_TEMPO_PATH, &st) == 0 && st.st_mtime != last_desired_mtime) {
                last_desired_mtime = st.st_mtime;
                FILE *fp = fopen(DESIRED_TEMPO_PATH, "r");
                if (fp) {
                    double bpm = 0.0;
                    if (fscanf(fp, "%lf", &bpm) == 1 && bpm >= 20.0 && bpm <= 999.0) {
                        size_t peers = link.numPeers();
                        if (peers <= 1) {
                            /* peers==0: alone, or Move hasn't joined yet —
                             * our proposal will be the session tempo.
                             * peers==1: just Move — force the set's tempo. */
                            auto state = link.captureAppSessionState();
                            state.setTempo(bpm, link.clock().micros());
                            link.commitAppSessionState(state);
                            LOG_INFO(LINK_SUB_LOG_SOURCE,
                                     "tempo override applied: %.2f BPM (peers=%zu)",
                                     bpm, peers);
                        } else {
                            LOG_INFO(LINK_SUB_LOG_SOURCE,
                                     "tempo override skipped: %.2f BPM requested, peers=%zu",
                                     bpm, peers);
                        }
                    }
                    fclose(fp);
                }
            }
        }

        /* Move's per-track channels are taken only while the shim's rebuild
         * wants them (link_audio_routing). Until the pub segment is open,
         * assume it does: that is the old behaviour, and it never loses the
         * rebuild's input. */
        const int move_in_wanted = pub_shm ? (pub_shm->move_in_wanted != 0) : 1;
        if (move_in_subscribed != -1 && move_in_wanted != move_in_subscribed) {
            LOG_INFO(LINK_SUB_LOG_SOURCE,
                     "Move track input %s — re-subscribing",
                     move_in_wanted ? "wanted" : "not wanted");
            g_channels_changed = true;
        }

        /* Create sources when channels change (every ~500ms worth of ticks) */
        if (g_channels_changed.exchange(false)) {
            /* Recorded before the empty-list early-out below, so a routing
             * change that finds no Move channels is consumed once instead of
             * re-triggering this block every tick. */
            move_in_subscribed = move_in_wanted;
            std::vector<PendingChannel> pending;
            {
                std::lock_guard<std::mutex> lock(g_pending_mu);
                pending = g_pending_channels;
            }

            /* Skip if no Move channels found — our own sink creation triggers
             * this callback, and Move's channels may not be in the transient list.
             * Clearing sources here would kill audio flow and trigger stale restart. */
            if (pending.empty()) {
                LOG_INFO(LINK_SUB_LOG_SOURCE, "channels changed but no Move channels found, keeping existing sources");
                continue;
            }

            /* Clear slot active flags before tearing down sources. Tracks
             * that disappeared this cycle won't be re-subscribed → stay
             * active=0 → shim falls through to native passthrough for that
             * slot instead of reading a stale silent ring forever. Slots
             * that ARE re-subscribed have active re-set by the source
             * callback on its first write. Relaxed atomics are fine — the
             * shim reads active with __sync_synchronize() anyway. */
            if (in_shm) {
                for (int i = 0; i < LINK_AUDIO_IN_SLOT_COUNT; i++) {
                    __atomic_store_n(&in_shm->slots[i].active, 0,
                                     __ATOMIC_RELAXED);
                }
            }

            sources.clear();
            LOG_INFO(LINK_SUB_LOG_SOURCE, "cleared old sources");

            /* Small delay to let SDK process the unsubscriptions */
            std::this_thread::sleep_for(std::chrono::milliseconds(100));

            sources.reserve(pending.size());

            for (const auto& pc : pending) {
                /* Skip Move's Main mix: the shim rebuilds Move's output from
                 * per-track slots 0-3 and never consumes Main. Subscribing to
                 * Main still forces Move to publish it on its Audio Worker
                 * threads every frame — measurable CPU on Move for zero
                 * benefit to us. Observed 2026-04-24: Main's ring overran
                 * every write (would_overrun == produced, max_avail == 0)
                 * confirming no consumer. Dropping the subscription removes
                 * ~20% of Move's Link publish load. */
                if (pc.name == "Main") {
                    LOG_INFO(LINK_SUB_LOG_SOURCE,
                             "skipping %s/Main (no consumer)", pc.peerName.c_str());
                    continue;
                }

                LOG_INFO(LINK_SUB_LOG_SOURCE, "subscribing to %s/%s...",
                         pc.peerName.c_str(), pc.name.c_str());

                /* Resolve Move channels to fixed slot indices. */
                /* Move publishes per-track audio with track-type suffixes:
                 * "1-MIDI" / "2-MIDI" / ... for MIDI tracks, "1-Audio" / ...
                 * for audio tracks (which Move 2.0 sets can have a mix of).
                 * The leading digit identifies the track and is enough to
                 * pick the slot regardless of the suffix. */
                /* Every pending channel is already this device's Move: the
                 * peer was chosen once, in the discovery callback, so discovery
                 * and slot mapping cannot disagree about it. */
                int slot_idx = lmp_track_slot(pc.name.c_str());

                /* A Move track nobody will read: with routing off the rebuild
                 * is off and the shim never reads /schwung-link-in, so the
                 * subscription would only make Move encode and send the track
                 * every frame. Publishing (the sinks below) does not need it. */
                if (slot_idx >= 0 && !move_in_wanted) {
                    LOG_INFO(LINK_SUB_LOG_SOURCE,
                             "skipping %s/%s (Move track input not wanted)",
                             pc.peerName.c_str(), pc.name.c_str());
                    continue;
                }

                if (slot_idx >= 0 && slot_idx < LINK_AUDIO_IN_SLOT_COUNT && in_shm) {
                    link_audio_in_slot_t *slot = &in_shm->slots[slot_idx];
                    /* First time we see this slot, stamp the name. */
                    if (slot->name[0] == '\0') {
                        strncpy(slot->name, pc.name.c_str(), sizeof(slot->name) - 1);
                        slot->name[sizeof(slot->name) - 1] = '\0';
                        LOG_INFO(LINK_SUB_LOG_SOURCE, "slot %d \xe2\x86\x90 Move|%s",
                                 slot_idx, pc.name.c_str());
                    }
                }

                try {
                    if (slot_idx >= 0 && slot_idx < LINK_AUDIO_IN_SLOT_COUNT && in_shm) {
                        /* Move channel: write received audio into the per-slot
                         * SPSC ring in /schwung-link-in so the shim (or future
                         * consumer) can mix it with shadow output.
                         *
                         * Callback runs on a Link-managed audio thread.
                         * MUST be realtime-safe: no logging, no allocation,
                         * no locks. Only lock-free ring writes + atomics. */
                        int slot_idx_cap = slot_idx;
                        link_audio_in_shm_t *in_shm_cap = in_shm;
                        sources.emplace_back(link, pc.id,
                            [slot_idx_cap, in_shm_cap](ableton::LinkAudioSource::BufferHandle h) {
                                g_buffers_received.fetch_add(1, std::memory_order_relaxed);

                                const size_t num_frames   = h.info.numFrames;
                                const size_t num_channels = h.info.numChannels;
                                const int16_t *samples    = h.samples;

                                /* Drop non-stereo / empty / null buffers. */
                                if (num_channels != 2) return;
                                if (num_frames == 0) return;
                                if (!samples) return;

                                g_in_shm_for_emit = in_shm_cap;
                                /* In SEQUENCE order, not arrival order: UDP may
                                 * swap two packets (link_audio_reorder.h). */
                                la_reorder_push(&g_reorder[slot_idx_cap], h.info.count,
                                                samples, num_frames, la_ring_emit,
                                                (void *)(intptr_t)slot_idx_cap);
                            });
                    } else {
                        /* Non-Move channel (e.g. ME-Ack loopback) — keep the
                         * original no-op so we don't regress the session /
                         * peer-announcement keepalive path. */
                        sources.emplace_back(link, pc.id,
                            [](ableton::LinkAudioSource::BufferHandle) {
                                g_buffers_received.fetch_add(1, std::memory_order_relaxed);
                            });
                    }
                    LOG_INFO(LINK_SUB_LOG_SOURCE, "subscription OK");
                } catch (const std::exception& e) {
                    LOG_ERROR(LINK_SUB_LOG_SOURCE, "subscription failed: %s", e.what());
                } catch (...) {
                    LOG_ERROR(LINK_SUB_LOG_SOURCE, "subscription failed: unknown error");
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }

            LOG_INFO(LINK_SUB_LOG_SOURCE, "%zu sources active", sources.size());
        }

        /* Try to open publisher shm if not yet available */
        if (!pub_shm && pub_shm_retries < 600) {
            /* Retry every ~1 second (100 ticks * 10ms) */
            if (tick % 100 == 0) try_open_pub_shm();
        }

        /* --- Publisher: read from shm, write to sinks --- */
        if (pub_shm) {
            for (int i = 0; i < LINK_AUDIO_PUB_SLOT_COUNT; i++) {
                link_audio_pub_slot_t *ps = &pub_shm->slots[i];
                bool is_active = ps->active != 0;

                /* Create/destroy sinks as slots activate/deactivate */
                if (is_active && !slots[i].was_active) {
                    char name[32];
                    if (i == LINK_AUDIO_PUB_MASTER_IDX)
                        snprintf(name, sizeof(name), "Schwung-Master");
                    else
                        snprintf(name, sizeof(name), "Schwung-%d", i + 1);
                    try {
                        /* maxNumSamples: 128 frames * 2 channels = 256 samples */
                        slots[i].sink = new ableton::LinkAudioSink(link, name, 256);
                        LOG_INFO(LINK_SUB_LOG_SOURCE, "created sink %s", name);
                    } catch (...) {
                        LOG_ERROR(LINK_SUB_LOG_SOURCE, "failed to create sink %s", name);
                        slots[i].sink = nullptr;
                    }
                    slots[i].last_read_pos = ps->write_pos;
                    slots[i].was_active = true;
                } else if (!is_active && slots[i].was_active) {
                    if (slots[i].sink) {
                        delete slots[i].sink;
                        slots[i].sink = nullptr;
                        char name[32];
                        if (i == LINK_AUDIO_PUB_MASTER_IDX)
                            snprintf(name, sizeof(name), "Schwung-Master");
                        else
                            snprintf(name, sizeof(name), "Schwung-%d", i + 1);
                        LOG_INFO(LINK_SUB_LOG_SOURCE, "destroyed sink %s", name);
                    }
                    slots[i].was_active = false;
                }

                /* Publish audio if sink exists and data is available */
                if (!slots[i].sink || !is_active) continue;

                uint32_t wp = ps->write_pos;
                __sync_synchronize();
                uint32_t rp = slots[i].last_read_pos;
                uint32_t avail = wp - rp;

                /* Skip if no new data or if we've fallen too far behind */
                if (avail == 0) continue;
                if (avail > LINK_AUDIO_PUB_SHM_RING_SAMPLES) {
                    /* Overrun — reset to current write position */
                    slots[i].last_read_pos = wp;
                    continue;
                }

                /* Each block is stamped with the time of its FIRST frame, on
                 * LINK'S clock. The newest sample in the ring was written about
                 * now (the shim writes every block, and we poll every 10 ms), so
                 * a block that starts N frames behind it began N/44100 s ago.
                 *
                 * ⚠ Two bugs lived here. The stamp came from steady_clock
                 * (CLOCK_MONOTONIC), but Link's clock on Linux is
                 * CLOCK_MONOTONIC_RAW: they drift apart with uptime as NTP slews
                 * one and not the other, measured at -372 ms after 27 h on a
                 * Move, and Live dropped every Schwung buffer as stale while
                 * Move's own channels played. And every block drained in one
                 * poll got the SAME stamp, so 3-4 buffers claimed one beat. */
                const auto newest_us = link.clock().micros();

                /* Drain in 128-frame (256-sample) blocks */
                while (avail >= LINK_AUDIO_PUB_BLOCK_SAMPLES) {
                    auto buffer = ableton::LinkAudioSink::BufferHandle(*slots[i].sink);
                    if (buffer) {
                        const int64_t frames_behind = (int64_t)(avail / 2);
                        const auto hostTime = newest_us - std::chrono::microseconds(
                            frames_behind * 1000000 / 44100);

                        /* Copy 128 stereo frames from ring to sink buffer */
                        for (int s = 0; s < LINK_AUDIO_PUB_BLOCK_SAMPLES; s++) {
                            buffer.samples[s] = ps->ring[rp & LINK_AUDIO_PUB_SHM_RING_MASK];
                            rp++;
                        }

                        auto sessionState = link.captureAudioSessionState();
                        double beats = sessionState.beatAtTime(hostTime, 4.0);

                        buffer.commit(sessionState,
                                      beats,
                                      4.0,                        /* quantum */
                                      LINK_AUDIO_PUB_BLOCK_FRAMES, /* numFrames */
                                      2,                           /* stereo */
                                      44100);                      /* sampleRate */

                        g_buffers_published.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        /* No subscriber for this sink — advance read pointer anyway */
                        rp += LINK_AUDIO_PUB_BLOCK_SAMPLES;
                    }

                    avail = wp - rp;
                }

                slots[i].last_read_pos = rp;
            }
        }

        /* Log stats every 30 seconds (3000 ticks at 10ms) */
        if (tick % 3000 == 0) {
            uint64_t rx = g_buffers_received.load(std::memory_order_relaxed);
            uint64_t tx = g_buffers_published.load(std::memory_order_relaxed);
            if (rx != last_rx_count || tx != last_tx_count) {
                LOG_INFO(LINK_SUB_LOG_SOURCE, "rx=%llu tx=%llu",
                         (unsigned long long)rx, (unsigned long long)tx);
                last_rx_count = rx;
                last_tx_count = tx;
            }
            for (int i = 0; i < LINK_AUDIO_IN_SLOT_COUNT; i++) {
                la_reorder_t *ro = &g_reorder[i];
                uint32_t re = __atomic_exchange_n(&ro->reordered, 0, __ATOMIC_RELAXED);
                uint32_t lo = __atomic_exchange_n(&ro->lost, 0, __ATOMIC_RELAXED);
                uint32_t la = __atomic_exchange_n(&ro->late, 0, __ATOMIC_RELAXED);
                uint32_t rs = __atomic_exchange_n(&ro->resyncs, 0, __ATOMIC_RELAXED);
                if (re || lo || la || rs) {
                    LOG_INFO(LINK_SUB_LOG_SOURCE,
                             "order slot=%d reordered=%u lost=%u late=%u resyncs=%u "
                             "-- Move's packets, put back in sequence order",
                             i, re, lo, la, rs);
                }
            }
        }
    }

    /* Cleanup */
    sources.clear();
    for (int i = 0; i < LINK_AUDIO_PUB_SLOT_COUNT; i++) {
        if (slots[i].sink) {
            delete slots[i].sink;
            slots[i].sink = nullptr;
        }
    }

    if (pub_shm) {
        munmap(pub_shm, sizeof(link_audio_pub_shm_t));
    }

    LOG_INFO(LINK_SUB_LOG_SOURCE, "shutting down (rx=%llu tx=%llu)",
             (unsigned long long)g_buffers_received.load(),
             (unsigned long long)g_buffers_published.load());
    unified_log_shutdown();
    return 0;
}
