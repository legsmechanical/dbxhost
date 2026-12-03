/* FILE-SCOPE part of the seq8.c single translation unit — SONG MODE.
 * #included by seq8.c just before seq8_state.c (so its handlers can call
 * these) and read by seq8_render.c at the bar boundary. Never compile alone.
 *
 * A SONG IS ONE CLIP CHAIN PER TRACK: an ordered list of (clip, bars) steps for
 * each of the eight tracks, edited one track at a time on the SONG screen. With
 * song mode on the transport plays all of them: every track whose chain has
 * steps launches its step 1 at the transport start, then each track counts ITS
 * OWN bars down on the bar line and hands over to ITS OWN next clip when they
 * run out — independently of every other track. Chains may be different
 * lengths, so they drift apart and meet again where their lengths do: 4, 5, 6
 * and 7 bars of four tracks is one 420-bar arrangement, not four copies of a
 * scene list.
 *
 * ⭑ WHY NOT SCENES. A step that named a SCENE row would move every track to the
 * same row at once, so a song could only ever play the 16 combinations the
 * scene grid already holds (Josh, 2026-12-02: "there would only be 16
 * permutations of clips per song which is likely not enough and would limit
 * creativity"). A chain per track makes the song's vocabulary every clip of
 * every track, each for as long as that track wants it.
 *
 * ⭑ TIMING IS THE DSP'S, NOT THE UI'S. The advance rides the same
 * `master_tick_in_step == 0 && global_tick % 16 == 0` boundary that a page stop
 * and a quantized launch use, so a song step changes exactly where a clip
 * launch would, and it keeps time while the UI is busy drawing.
 *
 * ⭑ A STEP CHANGE IS A CLIP LAUNCH for that ONE track — `pending_page_stop` +
 * `queued_clip`, the two fields `launch_scene` writes per track — so a step
 * sounds like the user pressing that clip, on the bar line, or it is a second
 * idea of what a launch is. A step naming the clip the track is already playing
 * leaves the track running: two such steps are a longer stay, not two launches.
 *
 * State: the song is PROJECT state (`sgn`/`sgsN` in the state file), never UI
 * sidecar state — an arrangement belongs to the project it arranges.
 */

#include <stdarg.h>

/* One track's chain emptied, playhead included. */
static void song_track_clear(seq8_instance_t *inst, int t) {
    if (t < 0 || t >= NUM_TRACKS) return;
    inst->song_len[t]    = 0;
    inst->song_pos[t]    = 0;
    inst->song_bar[t]    = 0;
    inst->song_parked[t] = 0;
    inst->song_skip[t]   = 0;
    inst->state_dirty    = 1;
}

/* Empty = no song: the transport behaves exactly as it did before song mode
 * existed. song_loop defaults ON (a song is a loop you can also leave running);
 * a cleared song keeps the toggle where the user left it. */
static void song_clear(seq8_instance_t *inst) {
    int t;
    for (t = 0; t < NUM_TRACKS; t++) song_track_clear(inst, t);
    inst->song_end = 0;
}

/* Does ANY track have a chain? The transport, the state file and the screen all
 * ask this rather than comparing eight lengths themselves. */
static int song_any_len(const seq8_instance_t *inst) {
    int t;
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->song_len[t] > 0) return 1;
    return 0;
}

/* Clamp everything the file or a set_param could have put out of range. Called
 * after a load and after every edit, so the render path reads sane values
 * without a second copy of these bounds. Also settles `song_end`: it is the
 * aggregate — every chain WITH STEPS has parked — so it can never say "over"
 * while a track still has somewhere to go. */
static void song_normalize(seq8_instance_t *inst) {
    int t, i, live = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->song_len[t] > SEQ8_SONG_MAX) inst->song_len[t] = SEQ8_SONG_MAX;
        for (i = 0; i < (int)inst->song_len[t]; i++) {
            if (inst->song_clip[t][i] > NUM_CLIPS - 1) inst->song_clip[t][i] = NUM_CLIPS - 1;
            if (inst->song_bars[t][i] < 1)  inst->song_bars[t][i] = 1;
            if (inst->song_bars[t][i] > SONG_BARS_MAX) inst->song_bars[t][i] = SONG_BARS_MAX;
        }
        if (inst->song_len[t] == 0) {
            inst->song_pos[t]    = 0;
            inst->song_bar[t]    = 0;
            inst->song_parked[t] = 0;
            inst->song_skip[t]   = 0;
        } else {
            if (inst->song_pos[t] >= inst->song_len[t])
                inst->song_pos[t] = (uint8_t)(inst->song_len[t] - 1);
            if (inst->song_bar[t] >= inst->song_bars[t][inst->song_pos[t]])
                inst->song_bar[t] = 0;
            if (!inst->song_parked[t]) live = 1;
        }
    }
    inst->song_on   = inst->song_on   ? 1 : 0;
    inst->song_loop = inst->song_loop ? 1 : 0;
    inst->song_end  = (song_any_len(inst) && !live) ? 1 : 0;
}

/* Write one step of one track's chain, extending it when idx == len (the
 * screen's "+ Add step"). An idx past the end is clamped to the end, so a stale
 * UI cannot punch a hole in a chain. */
static void song_set_step(seq8_instance_t *inst, int t, int idx, int clip, int bars) {
    if (t < 0 || t >= NUM_TRACKS) return;
    if (idx < 0) idx = 0;
    if (idx > (int)inst->song_len[t]) idx = (int)inst->song_len[t];
    if (idx >= SEQ8_SONG_MAX) return;
    if (idx == (int)inst->song_len[t]) inst->song_len[t] = (uint8_t)(idx + 1);
    inst->song_clip[t][idx] = (uint8_t)(clip < 0 ? 0 : clip);
    inst->song_bars[t][idx] = (uint8_t)(bars < 1 ? 1 : bars);
    song_normalize(inst);
    inst->state_dirty = 1;
}

/* Remove a step from one track's chain; the rest close up. A chain that loses
 * the step it was playing keeps its playhead inside the list (normalize). */
static void song_del_step(seq8_instance_t *inst, int t, int idx) {
    int i;
    if (t < 0 || t >= NUM_TRACKS) return;
    if (idx < 0 || idx >= (int)inst->song_len[t]) return;
    for (i = idx; i < (int)inst->song_len[t] - 1; i++) {
        inst->song_clip[t][i] = inst->song_clip[t][i + 1];
        inst->song_bars[t][i] = inst->song_bars[t][i + 1];
    }
    inst->song_len[t]--;
    if (inst->song_pos[t] > idx && inst->song_pos[t] > 0) inst->song_pos[t]--;
    song_normalize(inst);
    inst->state_dirty = 1;
}

/* Move ONE track's chain to `pos` and ask that track for its clip, AT the
 * boundary the caller is standing on. Same two fields `launch_scene` writes for
 * a playing track; the per-track page-stop block in render_block performs the
 * switch a few lines later in this same tick, so the change is heard on the
 * bar. The other tracks are not touched — that independence is the point. */
static void song_goto(seq8_instance_t *inst, int t, int pos) {
    seq8_track_t *tr;
    int clip;
    if (t < 0 || t >= NUM_TRACKS) return;
    if (pos < 0 || pos >= (int)inst->song_len[t]) return;
    tr   = &inst->tracks[t];
    clip = (int)inst->song_clip[t][pos];
    inst->song_pos[t]    = (uint8_t)pos;
    inst->song_bar[t]    = 0;
    inst->song_parked[t] = 0;
    /* A step that names the clip this track is already playing leaves it
     * running. Two such steps are a LONGER STAY on it, not two launches — a
     * relaunch would silence the track and anchor its playhead again on the
     * bar line, which is audible on anything longer than a bar and pointless
     * on anything shorter. */
    if (tr->clip_playing && (int)tr->active_clip == clip) return;
    if (tr->clip_playing) tr->pending_page_stop = 1;
    tr->queued_clip   = (int8_t)clip;
    tr->will_relaunch = 0;
}

/* Transport start with song mode on: each chain's step 1 clip becomes that
 * track's active clip, armed to play. Called at the TOP of ext_transport_start,
 * before that function resets each track's playhead from its active clip —
 * which is why the active clip is set here rather than queued: the transport
 * start is already the boundary, and there is no earlier one to queue for.
 * A track with no steps is left exactly as it is: a song may arrange two tracks
 * and leave the others to the player. */
static void song_transport_start(seq8_instance_t *inst) {
    int t;
    inst->song_end = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->song_pos[t]    = 0;
        inst->song_bar[t]    = 0;
        inst->song_parked[t] = 0;
        inst->song_skip[t]   = 0;
    }
    if (!inst->song_on || inst->song_suspend) return;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        if (inst->song_len[t] == 0) continue;
        tr->active_clip       = inst->song_clip[t][0];
        tr->queued_clip       = -1;
        tr->pending_page_stop = 0;
        tr->will_relaunch     = 1;   /* the track's own clip plays, empty or not */
        pfx_sync_from_clip(tr);
    }
}

/* The bar boundary, per track. Returns after counting this bar for every chain,
 * advancing each track that ran out, or parking it. Cheap by design: a handful
 * of byte comparisons per track, no allocation, no I/O — this runs on the audio
 * thread. */
static void song_bar_boundary(seq8_instance_t *inst) {
    int t, live = 0;
    /* SUSPENDED: the chains hold their step AND their bar, so resuming counts
     * the rest of the step that was interrupted rather than skipping it. */
    if (!inst->song_on || inst->song_suspend || !song_any_len(inst)) return;
    for (t = 0; t < NUM_TRACKS; t++) {
        int next;
        if (inst->song_len[t] == 0) continue;
        if (inst->song_pos[t] >= inst->song_len[t]) {
            inst->song_pos[t] = 0;
            inst->song_bar[t] = 0;
        }
        if (inst->song_parked[t]) continue;   /* parked: that clip keeps playing */
        if (inst->song_skip[t]) {             /* the bar a resume landed in */
            inst->song_skip[t] = 0;
            live = 1;    /* ⚠ still running: without this the aggregate below
                          * read the chain as finished and the SONG screen said
                          * END on the very bar the resume landed in (device,
                          * 2026-12-03). */
            continue;
        }
        if (inst->song_bar[t] + 1 < inst->song_bars[t][inst->song_pos[t]]) {
            inst->song_bar[t]++;
        } else {
            next = (int)inst->song_pos[t] + 1;
            if (next >= (int)inst->song_len[t]) {
                if (!inst->song_loop) {
                    inst->song_parked[t] = 1;
                    inst->song_bar[t]    = inst->song_bars[t][inst->song_pos[t]];
                    continue;
                }
                next = 0;
            }
            song_goto(inst, t, next);
        }
        if (!inst->song_parked[t]) live = 1;
    }
    /* The song as a whole is over when every chain with steps has parked; one
     * track still running (a longer chain) means it is not. */
    inst->song_end = live ? 0 : 1;
}

/* --- song_state: every chain, for the SONG screen ------------------------
 *
 *   "<on> <loop> <end> <suspend>" then, for each track, "|<len> <pos> <bar> <parked>"
 *   followed by its len "clip:bars" pairs.
 *
 * Read when the screen opens and after each edit, never per tick — the live
 * playheads ride state_snapshot [69..86] instead. Groups are separated by '|'
 * so the UI parses eight lists without counting, and a track with no steps is
 * the four-value group ^0 0 0 0' with nothing after it. */
/* LEAVE SUSPEND: put every track back on the step its chain was holding, at the
 * next bar line — the same boundary every other clip change uses, so the song
 * comes back in time instead of cutting in mid-bar. The step plays IN FULL from
 * there: the bars counted before the suspend are given back. */
static void song_resume(seq8_instance_t *inst) {
    int t;
    if (!inst->song_on || !inst->playing) return;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        int clip;
        if (inst->song_len[t] == 0) continue;
        if (inst->song_pos[t] >= inst->song_len[t]) inst->song_pos[t] = 0;
        clip = (int)inst->song_clip[t][inst->song_pos[t]];
        inst->song_bar[t]    = 0;
        inst->song_parked[t] = 0;
        /* The bar the resume lands in belongs to the held step, not to the one
         * after it: without this the transport's next bar line would count a
         * bar that was never played and step on immediately. */
        inst->song_skip[t]   = 1;
        /* Take the track BACK if the player launched something while the song
         * was suspended — that is what "come back to it" means. */
        if (tr->clip_playing && (int)tr->active_clip == clip) continue;
        if (tr->clip_playing) tr->pending_page_stop = 1;
        tr->queued_clip = (int8_t)clip;
    }
    inst->song_end = 0;
}

static void song_state_put(char *out, int out_len, int *at, const char *fmt, ...) {
    va_list ap;
    int r;
    if (*at >= out_len - 1) return;
    va_start(ap, fmt);
    r = vsnprintf(out + *at, (size_t)(out_len - *at), fmt, ap);
    va_end(ap);
    if (r > 0) *at += r;
    if (*at > out_len - 1) *at = out_len - 1;
}

static int song_state_print(const seq8_instance_t *inst, char *out, int out_len) {
    int at = 0, t, i;
    if (!inst) return snprintf(out, (size_t)out_len, "0 1 0");
    song_state_put(out, out_len, &at, "%d %d %d %d",
                   (int)inst->song_on, (int)inst->song_loop, (int)inst->song_end,
                   (int)inst->song_suspend);
    for (t = 0; t < NUM_TRACKS; t++) {
        song_state_put(out, out_len, &at, "|%d %d %d %d",
                       (int)inst->song_len[t], (int)inst->song_pos[t],
                       (int)inst->song_bar[t], (int)inst->song_parked[t]);
        for (i = 0; i < (int)inst->song_len[t] && i < SEQ8_SONG_MAX; i++)
            song_state_put(out, out_len, &at, " %d:%d",
                           (int)inst->song_clip[t][i], (int)inst->song_bars[t][i]);
    }
    return at;
}
