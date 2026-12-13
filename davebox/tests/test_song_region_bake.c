/* tests/test_song_region_bake.c — Bake of a unique region's own copy (the bake
 * key and print_offline on its hidden row; seq8_bake_region.c). That it sounds
 * the same is test_song_region_bake_fuzz.c's; here, what it does to the copy:
 *   1. the copy holds what the region plays, as long as the region, whatever
 *      loop count is sent; an echo past the end kept as its tail; its effects
 *      reset; the region, its row and its place unmoved; one Undo step, Redo;
 *   2. an effect set after the bake works on the baked notes, and baking twice
 *      changes nothing;
 *   3. baked while the song plays it, and an edit landing meanwhile baked in;
 *   4. the Session clip it came from is untouched, and so is another unique
 *      region's copy;
 *   5. a drum copy: one lane, then the clip; a lane's Gate kept;
 *   6. a Slicer copy: every note keeps its own sound, two on one step too;
 *   7. a copy Merge made: its regions' effects kept as automation, baked in
 *      as they play and gone with the effects; and the notes Merge wrote (an echo's, an arpeggio's)
 *      keep their place, not echoed again by an effect set after it;
 *   8. through a POST MIDI FX module;
 *   9. saved and loaded: the same copy, its tail too;
 *  11. looped, what it rings past its end plays over the turn, as it did;
 *  12. a chord's notes stay in the order they play in;
 *  10. refused, nothing changed: a hidden row no region plays, the wrong kind
 *      of bake, no room. */
#include "unroll_fuzz.h"

static unsigned g_seq = 10;
static int wait_ans(hx_t *h) {
    char v[64], want[32];
    const int n = snprintf(want, sizeof want, "%u ", g_seq);
    for (int k = 0; k < 4000; k++) {
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strncmp(v, want, (size_t)n), "bake_ready answers another bake");
        if (atoi(v + n)) return atoi(v + n);
        hx_render(h, 1);
    }
    return 0;
}
static void bake_go(hx_t *h, int t, int c, int m, int lane) {
    char v[64];
    snprintf(v, sizeof v, "%d %d %d 4 %d 1 %u", t, c, m, lane, ++g_seq);      /* (4 loops, wrapped: a Session clip's) */
    hx_set_param(h, "bake", v);
}
static int bake(hx_t *h, int t, int c, int m, int lane) { bake_go(h, t, c, m, lane); return wait_ans(h); }
static int row_of(hx_t *h, int t, int start, song_rb_entry_t *out) {
    song_rb_entry_t e;
    HX_ASSERT(song_entry_at(h, t, (uint32_t)start, &e) >= 0 && e.slot < 0, "rig: the copy");
    if (out) *out = e;
    return CLIP_HID0 + e.row;
}
static int count(const clip_t *cl, int pitch, int tail) {    /* tail 0: inside, 1: past its length */
    const uint32_t end = (uint32_t)cl->length * cl->ticks_per_step;
    int n = 0;
    for (int i = 0; i < cl->note_count; i++)
        n += cl->notes[i].active && (pitch < 0 || cl->notes[i].pitch == pitch) && (cl->notes[i].tick >= end) == tail;
    return n;
}
static const note_t *at(const clip_t *cl, uint32_t tick, int pitch) {
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].tick == tick && (pitch < 0 || cl->notes[i].pitch == pitch)) return &cl->notes[i];
    return NULL;
}
static void fx(hx_t *h, int t, int c, const char *v) {
    char k[48];
    snprintf(k, sizeof k, "t%d_c%d_pfx_set", t, c);
    hx_set_param(h, k, v);
}
static uint64_t clip_sum(const clip_t *cl) {
    uint64_t x = bk_mix(BK_H0, cl->notes, (size_t)cl->note_count * sizeof(note_t));
    x = bk_mix(x, &cl->length, sizeof cl->length);
    return bk_mix(x, &cl->pfx_params, sizeof cl->pfx_params);
}

/* the clip's lanes that automate its own effects */
static int settings(const seq8_instance_t *I, int t, int c) {
    int n = 0;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &I->pa_entries[i];
        n += e->used && e->track == t && e->clip == c && e->count && pa_target_is_seq(I->pa_targets[e->target], NULL, NULL);
    }
    return n;
}

/* the note-ons of track t with the song looping [st, st + len), three times round */
static void loop_play(hx_t *h, int st, int len, int t, ev_t *o, int *n) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    const int ch = I->tracks[t].channel & 0x0F;
    char v[32];
    snprintf(v, sizeof v, "%d %d", st, st + len);
    hx_set_param(h, "song_loop", v);
    hx_set_param(h, "song_loop_on", "1");
    hx_render(h, 400);
    hx_clear_capture(h);
    song_play_from(h, (uint32_t)st);
    const double bpt = (double)I->tick_threshold / (double)I->tick_delta;       /* blocks a tick */
    hx_render(h, (int)((double)ST(len) * 3.0 * bpt));
    *n = 0;
    for (int i = 0; i < hx_stub_event_count() && *n < EV_MAX; i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind == HX_PARAM_SET || (e->bytes[1] & 0xF0) != 0x90 || !e->bytes[3] || (e->bytes[1] & 0x0F) != ch) continue;
        o[*n].a = e->bytes[2];
        o[(*n)++].tick = (uint32_t)((double)e->block / bpt);
    }
    hx_set_param(h, "transport", "stop");
    hx_set_param(h, "song_loop_clear", "");
    hx_render(h, 40);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    seq8_track_t *tr = &I->tracks[1];

    /* ---- 1: melodic ---- */
    hx_set_param(h, "t1_c0_step_0_toggle", "48 100");
    hx_set_param(h, "t1_c0_step_15_toggle", "60 100");
    HX_ASSERT(sv_link_len(h, 0, 1, 0, 32) == 0 && sv_unique(h, 0) == 0, "rig: unique, two bars");
    HX_ASSERT(sv_link_len(h, 32, 1, 0, 32) == 0 && sv_unique(h, 32) == 0, "rig: and a second");
    song_rb_entry_t e, e2;
    const int c = row_of(h, 1, 0, &e), c2 = row_of(h, 1, 32, NULL);
    clip_t *cl = &tr->clips[c];
    HX_ASSERT(count(cl, -1, 0) == 4 && cl->length == 32, "rig: the copy holds both passes");
    fx(h, 1, c, "delay_level 127"); fx(h, 1, c, "delay_repeats 2"); fx(h, 1, c, "delay_time 5");
    fx(h, 1, c, "noteFX_offset 5"); fx(h, 1, c, "noteFX_velocity -20");
    hx_render(h, 2);
    const uint64_t s0 = clip_sum(&tr->clips[0]), s2 = clip_sum(&tr->clips[c2]), was = clip_sum(cl);
    HX_ASSERT(bake(h, 1, c, 0, 0) == 1, "the copy baked");
    HX_ASSERT(cl->length == 32, "as long as the region, not four times it");
    HX_ASSERT(cl->pfx_params.repeat_times == 0 && cl->pfx_params.note_offset == 0 && cl->pfx_params.velocity_offset == 0,
              "its effects reset");
    HX_ASSERT(at(cl, 0, 53) && at(cl, 0, 53)->vel == 80 && at(cl, ST(1), 53) && at(cl, ST(2), 53), "the note, its effects and its echoes written in");
    HX_ASSERT(count(cl, -1, 1) == 2, "the last note's two echoes past the end kept as its tail");
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].tick >= ST(32)) HX_ASSERT(cl->notes[i].pad[1] == FL_PAD_TAIL, "...marked as one");
    HX_ASSERT(row_of(h, 1, 0, &e2) == c && e2.off == e.off && e2.len == e.len && e2.id == e.id, "the region as it was");
    HX_ASSERT(clip_sum(&tr->clips[0]) == s0 && clip_sum(&tr->clips[c2]) == s2, "4: the Session clip and the other region's copy untouched");
    const uint64_t done = clip_sum(cl);
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(clip_sum(cl) == was, "Undo puts the copy back, its effects too");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(clip_sum(cl) == done, "Redo bakes it again");

    /* ---- 2: baked again; an effect after it ---- */
    HX_ASSERT(bake(h, 1, c, 0, 0) == 1 && clip_sum(cl) == done, "baked again with nothing set: the same copy");
    fx(h, 1, c, "noteFX_offset 2");
    HX_ASSERT(bake(h, 1, c, 0, 0) == 1 && at(cl, 0, 55) && !at(cl, 0, 53), "an effect set after it is baked on top");

    /* ---- 3: while it plays; an edit meanwhile ---- */
    fx(h, 1, c, "noteFX_offset -2");
    song_play_from(h, 0);
    hx_render(h, 20);
    HX_ASSERT(I->playing && tr->active_clip == c, "rig: the song plays the copy");
    I->lane_pump_inline = 0;
    bake_go(h, 1, c, 0, 0);
    hx_render(h, 2);
    lane_pool_refill(I);
    {
        char k[48];
        snprintf(k, sizeof k, "t1_c%d_step_20_toggle", c);
        hx_set_param(h, k, "70 100");
    }
    I->lane_pump_inline = 1;
    HX_ASSERT(wait_ans(h) == 1 && I->playing, "baked as it plays, and it plays on");
    HX_ASSERT(at(cl, 0, 53) && at(cl, ST(20), 68), "the edit made meanwhile is in it");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 8);

    /* ---- 5: drum ---- */
    {
        hx_set_param(h, "t0_l0_note_add", "0 100 24");
        hx_set_param(h, "t0_l1_note_add", "96 100 24");
        HX_ASSERT(sv_link_len(h, 64, 0, 0, 16) == 0 && sv_unique(h, 64) == 0, "rig: a drum copy");
        const int dcn = row_of(h, 0, 64, NULL);
        drum_clip_t *dc = I->tracks[0].drum_clips[dcn];
        for (int l = 0; l < 2; l++) {
            drum_lane_t *ln = dl_w(I, dc, l);
            ln->pfx_params.repeat_times = 1; ln->pfx_params.delay_level = 127; ln->pfx_params.delay_time_idx = 5;
            ln->pfx_params.gate_time = 60;
        }
        HX_ASSERT(bake(h, 0, dcn, 1, 1) == 1, "one lane baked");
        HX_ASSERT(dl_r(dc, 1)->clip.note_count == 2 && dl_r(dc, 1)->pfx_params.repeat_times == 0 && dl_r(dc, 1)->pfx_params.gate_time == 60,
                  "its echo written in, its delay reset, its Gate kept");
        HX_ASSERT(dl_r(dc, 0)->clip.note_count == 1 && dl_r(dc, 0)->pfx_params.repeat_times == 1, "the other lane as it was");
        HX_ASSERT(bake(h, 0, dcn, 2, 0) == 1, "the clip baked");
        HX_ASSERT(dl_r(dc, 0)->clip.note_count == 2 && dl_r(dc, 1)->clip.note_count == 2 && dl_r(dc, 0)->clip.length == 16, "every lane, one bar");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(dl_r(dc, 0)->clip.note_count == 1 && dl_r(dc, 0)->pfx_params.repeat_times == 1, "Undo");
        HX_ASSERT(bake(h, 0, dcn, 0, 0) < 0 && dl_r(dc, 0)->clip.note_count == 1, "10: a melodic bake of a drum copy refused");
    }

    /* ---- 6: Slicer ---- */
    {
        I->tracks[6].pad_mode = PAD_MODE_SLICER;
        clip_t *s = &I->tracks[6].clips[0];
        char k[48], v[32];
        snprintf(v, sizeof v, "%d 100", AU_NOTE_BASE);
        hx_set_param(h, "t6_c0_step_0_toggle", v);
        HX_ASSERT(s->note_count == 1 && sv_link_len(h, 80, 6, 0, 16) == 0 && sv_unique(h, 80) == 0, "rig: a Slicer copy");
        const int sc = row_of(h, 6, 80, NULL);
        s = &I->tracks[6].clips[sc];
        clip_insert_note(s, 5, 10, AU_NOTE_BASE + 1, 100);       /* two on step 0, the second with its own sound */
        s->step_xrev[0] = AU_SDIR_REV; s->step_xsemi[0] = 3;
        s->xs_n = 1; s->xs[0][0] = AU_SDIR_SLICE; s->xs[0][1] = 7; s->xs[0][4] = 50;
        s->notes[1].pad[0] = 1;
        clip_build_steps_from_notes(s);
        snprintf(k, sizeof k, "t6_c%d_pfx_set", sc);
        hx_set_param(h, k, "delay_level 127"); hx_set_param(h, k, "delay_repeats 1"); hx_set_param(h, k, "delay_time 8");
        hx_set_param(h, k, "delay_retrig 0");
        HX_ASSERT(bake(h, 6, sc, 0, 0) == 1 && s->note_count == 2, "the Slicer copy baked: a Slicer plays no echo, so none is written in");
        for (int i = 0; i < s->note_count; i++) {
            const note_t *n = &s->notes[i];
            const uint16_t d = note_step(n->tick, s->cap, s->ticks_per_step);
            const int own = n->pad[0] != 0, semi = own ? (int8_t)s->xs[n->pad[0] - 1][1] : (int8_t)s->step_xsemi[d];
            const int dir = own ? s->xs[n->pad[0] - 1][0] : s->step_xrev[d];
            const int first = n->pitch == AU_NOTE_BASE;
            HX_ASSERT(semi == (first ? 3 : 7) && dir == (first ? AU_SDIR_REV : AU_SDIR_SLICE),
                      "every note its own pitch and Dir");
        }
        snprintf(k, sizeof k, "t6_c%d_step_0_xsemi", sc);
        hx_set_param(h, k, "-5");
        HX_ASSERT(s->notes[0].pad[0] && s->notes[1].pad[0] && s->notes[0].tick < ST(1) && s->notes[1].tick < ST(1), "rig: two with a sound of their own");
        for (int i = 0; i < 2; i++)
            HX_ASSERT((int8_t)s->xs[s->notes[i].pad[0] - 1][1] == -5
                      && s->xs[s->notes[i].pad[0] - 1][0] == (s->notes[i].pitch == AU_NOTE_BASE ? AU_SDIR_REV : AU_SDIR_SLICE),
                      "the step's pitch set: its notes' own too, the rest of their sound kept");
    }

    /* ---- 7: a copy Merge made ---- */
    {
        hx_set_param(h, "t2_convert_to_melodic", "");
        conv_wait(h, 2);
        hx_set_param(h, "t2_c0_step_0_toggle", "50 100");
        hx_set_param(h, "t2_c1_step_0_toggle", "52 100");
        fx(h, 2, 0, "delay_level 127"); fx(h, 2, 0, "delay_repeats 2"); fx(h, 2, 0, "delay_time 5"); fx(h, 2, 0, "delay_pitch_fb 1");
        /* its regions' effects live, as its automation */
        HX_ASSERT(sv_link_len(h, 96, 2, 0, 16) == 0 && sv_link_len(h, 112, 2, 1, 16) == 0 && sv_combine(h, 96, 112) == 0, "rig: merged");
        int mc = row_of(h, 2, 96, NULL);
        clip_t *m = &I->tracks[2].clips[mc];
        HX_ASSERT(m->note_count == 2 && settings(I, 2, mc) > 0, "rig: its delay is automated, off from the second region on");
        const int lanes = settings(I, 2, mc);
        HX_ASSERT(bake(h, 2, mc, 0, 0) == 1, "baked");
        HX_ASSERT(m->note_count == 4 && at(m, 0, 50) && at(m, ST(1), 51) && at(m, ST(2), 52) && at(m, ST(16), 52),
                  "the first region's echoes written in, none after the second's note");
        HX_ASSERT(settings(I, 2, mc) == 0 && m->pfx_params.repeat_times == 0, "the automation written in is gone with the effects");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(m->note_count == 2 && settings(I, 2, mc) == lanes, "Undo: the notes, and the automation");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(m->note_count == 4 && settings(I, 2, mc) == 0, "Redo");
        /* written in: effects no automation carries (two ways of Random) */
        fx(h, 2, 0, "delay_pitch_random 1"); fx(h, 2, 1, "delay_pitch_random 1"); fx(h, 2, 1, "delay_pitch_random_mode 0");
        fx(h, 2, 1, "delay_level 127"); fx(h, 2, 1, "delay_repeats 1"); fx(h, 2, 1, "delay_time 5");
        HX_ASSERT(sv_link_len(h, 160, 2, 0, 16) == 0 && sv_link_len(h, 176, 2, 1, 16) == 0 && sv_combine(h, 160, 176) == 0, "rig: merged");
        mc = row_of(h, 2, 160, NULL);
        m = &I->tracks[2].clips[mc];
        int own = 0;
        for (int i = 0; i < m->note_count; i++) own += m->notes[i].pad[1] == FL_PAD_OWN;
        HX_ASSERT(own == 3 && m->note_count == 5, "rig: Merge wrote the three echoes in");
        const uint64_t ms = clip_sum(m);
        HX_ASSERT(bake(h, 2, mc, 0, 0) == 1 && clip_sum(m) == ms, "baked with nothing set: as Merge left it");
        fx(h, 2, mc, "delay_level 127"); fx(h, 2, mc, "delay_repeats 1"); fx(h, 2, mc, "delay_time 8");
        HX_ASSERT(bake(h, 2, mc, 0, 0) == 1, "...and with a delay set");
        HX_ASSERT(m->note_count == 7 && at(m, ST(2), 50) && at(m, ST(18), 52), "the clip's notes echoed once, Merge's echoes not again");
    }

    /* ---- 8: a POST module (the stand-in: every note 12 higher) ---- */
    {
        hx_set_param(h, "t3_c0_step_0_toggle", "48 100");
        hx_set_param(h, "t3_c0_step_15_toggle", "50 100");
        HX_ASSERT(sv_link_len(h, 128, 3, 0, 32) == 0 && sv_unique(h, 128) == 0, "rig");
        const int pc = row_of(h, 3, 128, NULL);
        const clip_t *p = &I->tracks[3].clips[pc];
        char v[32], b[16] = "";
        hx_set_param(h, "t3_route", "schwung");
        hx_set_param(h, "t3_fxpost", "1");
        fx(h, 3, pc, "noteFX_offset 1"); fx(h, 3, pc, "delay_level 127"); fx(h, 3, pc, "delay_repeats 1"); fx(h, 3, pc, "delay_time 8");
        snprintf(v, sizeof v, "3 %d 3 1", pc);
        hx_set_param(h, "print_offline", v);
        for (int i = 0; i < 200; i++) { hx_render(h, 1); hx_get_param(h, "print_state", b, sizeof b); if (atoi(b) != 2) break; }
        HX_ASSERT(atoi(b) == 3, "the print finished");
        HX_ASSERT(p->length == 32 && count(p, 61, 0) == 4 && count(p, 63, 0) == 2 && count(p, 63, 1) == 1 && p->note_count == 7,
                  "the module's notes through the effects, over the region (the echo the next note cuts gone), the last one its tail");
        HX_ASSERT(p->pfx_params.note_offset == 0 && p->pfx_params.repeat_times == 0, "the effects reset");
        hx_set_param(h, "print_done", "1");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(count(p, 48, 0) == 2 && p->note_count == 4, "Undo");
    }

    /* ---- 11: a loop turning back at its end: what rings past it, as live ---- */
    for (int d = 0; d < 2; d++) {
        static ev_t A[EV_MAX], B[EV_MAX];
        int an = 0, bn = 0;
        const int t = d ? 6 : 5, st = 192 + d * 16;
        if (d) { hx_set_param(h, "t6_convert_to_drum", ""); hx_render(h, 200); hx_set_param(h, "t6_l0_note_add", "14 100 6"); }
        else hx_set_param(h, "t5_c0_step_14_toggle", "48 100");
        HX_ASSERT(sv_link_len(h, st, t, 0, 16) == 0 && sv_unique(h, st) == 0, "rig");
        const int lc = row_of(h, t, st, NULL);
        if (d) {
            drum_lane_t *ln = dl_w(I, I->tracks[6].drum_clips[lc], 0);
            ln->pfx_params.delay_level = 127; ln->pfx_params.repeat_times = 3; ln->pfx_params.delay_time_idx = 5; ln->pfx_params.delay_retrig = 0;
        } else { fx(h, 5, lc, "delay_level 127"); fx(h, 5, lc, "delay_repeats 3"); fx(h, 5, lc, "delay_time 5"); fx(h, 5, lc, "delay_retrig 0"); }
        loop_play(h, st, 16, t, A, &an);
        HX_ASSERT(bake(h, t, lc, d ? 2 : 0, 0) == 1, "baked");
        loop_play(h, st, 16, t, B, &bn);
        HX_ASSERT(an == bn && an >= 9, "the loop plays as many notes");
        for (int i = 0; i < an; i++)
            HX_ASSERT(A[i].a == B[i].a && A[i].tick + 1 >= B[i].tick && A[i].tick <= B[i].tick + 1, "...each where it was, over the turn too");
    }

    /* ---- 12: a chord's notes stay in their order ---- */
    {
        hx_set_param(h, "t5_c1_step_2_toggle", "67 100");
        hx_set_param(h, "t5_c1_step_2_set_notes", "67 60 72 55");
        HX_ASSERT(sv_link_len(h, 240, 5, 1, 16) == 0 && sv_unique(h, 240) == 0, "rig");
        const int oc = row_of(h, 5, 240, NULL);
        const clip_t *o = &I->tracks[5].clips[oc];
        int was[8], n = 0, k = 0;
        for (int i = 0; i < o->note_count && n < 8; i++) if (o->notes[i].active) was[n++] = o->notes[i].pitch;
        HX_ASSERT(n == 4, "rig: a chord");
        HX_ASSERT(bake(h, 5, oc, 0, 0) == 1, "baked");
        for (int i = 0; i < o->note_count; i++)
            if (o->notes[i].active) { HX_ASSERT(k < n && o->notes[i].pitch == was[k], "the order they play in"); k++; }
        HX_ASSERT(k == n, "all of them");
        /* ...a Session clip's bake the same (one stage, bake_same_pitch), wrapped and not */
        const clip_t *sc = &I->tracks[5].clips[1];
        for (int w = 0; w < 2; w++) {
            char v[48];
            snprintf(v, sizeof v, "5 1 0 1 0 %d %u", w, ++g_seq);
            hx_set_param(h, "bake", v);
            HX_ASSERT(wait_ans(h) == 1, "a Session bake");
            for (int i = k = 0; i < sc->note_count; i++)
                if (sc->notes[i].active) { HX_ASSERT(k < n && sc->notes[i].pitch == was[k], "a Session clip's chord"); k++; }
            HX_ASSERT(k == n, "all of them");
        }
    }
    /* ---- 10: refused ---- */
    {
        int free_c = -1;
        for (int r = 0; r < SONG_ROWS && free_c < 0; r++) if (song_rg_on_clip(&I->song, 1, CLIP_HID0 + r) < 0) free_c = CLIP_HID0 + r;
        HX_ASSERT(bake(h, 1, free_c, 0, 0) < 0, "a hidden row no region plays");
        HX_ASSERT(bake(h, 1, CLIP_SLOTS, 0, 0) < 0 && bake(h, 1, NUM_CLIPS, 0, 0) < 0, "no such clip");
    }
    /* ---- 9: saved and loaded ---- */
    {
        song_save_blob(I, song_blob);
        hx_t *h2 = hx_create(NULL);
        song_load_blob((seq8_instance_t *)h2->inst, song_blob);
        hx_render(h2, 8);
        const clip_t *l = &((seq8_instance_t *)h2->inst)->tracks[1].clips[row_of(h2, 1, 0, NULL)];
        HX_ASSERT(l->length == 32 && count(l, -1, 0) == count(cl, -1, 0) && count(l, -1, 1) == count(cl, -1, 1) && count(l, -1, 1) > 0,
                  "saved and loaded, its tail too");
        hx_destroy(h2);                    /* (one instance at a time: h goes with the process) */
    }
    printf("PASS: song region bake (its span, tail, effects, Undo and Redo; again; playing, an edit meanwhile; drum lane and clip; Slicer sounds; "
           "a merged copy; a POST module; save and load; refused)\n");
    return 0;
}
