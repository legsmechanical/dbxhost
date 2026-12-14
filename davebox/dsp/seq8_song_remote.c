/* The song as the browser editor sees it: its fields of the remote snapshot.
 *
 * Part of the seq8.c single translation unit (#included by seq8_song.c), NOT
 * a standalone TU. What the browser asks for comes in as ui_ask
 * (seq8_remote.c) and is done by the device UI through the song_* keys; this
 * file only reports.
 *
 *   rui_song     "length:loop set:loop on:a:b"   (master steps)
 *   rui_song_pos "run:pos:tracks off:devms:tempo x 100"
 *   rui_song_sr  "id:start:len:flags:tracks:color;…"      the regions
 *   rui_song_rg  "start:len:off:slot:id:row;…/…"          each track's entries
 *                (slot: the Session clip a link plays, -1 a copy on `row`)
 *   rui_song_cs  each Session clip's length, "n n …", track by track
 *   rui_song_pic "track:clip:length:picture;…"  each clip the song plays
 *                (length: its content, in master steps; remote_pics) */

/* One pass over a clip's notes into `pic`: `full` ticks in RPIC_W columns, the
 * clip's loop window again and again over them (a drum lane shorter than its
 * clip's longest), the highest note that starts in each ('A' low … 'X' high
 * over lo..hi), '.' where none does. With pic NULL, only widens lo..hi.
 * Returns the notes read. */
static int rpic_scan(const clip_t *cl, int pitch, uint32_t full, int *lo, int *hi, char *pic) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t from = cl->loop_start * tps, win = (cl->length ? cl->length : 1) * tps;
    clip_view_t v;
    clip_view(cl, &v);
    uint16_t nc = __atomic_load_n(&cl->note_count, __ATOMIC_ACQUIRE);
    if (nc > v.ncap) nc = v.ncap;
    for (uint16_t k = 0; k < nc; k++) {
        const note_t *nt = &v.notes[k];
        if (!nt->active || nt->tick < from || nt->tick - from >= win) continue;
        const int p = pitch >= 0 ? pitch : nt->pitch;
        if (!pic) { if (p < *lo) *lo = p; if (p > *hi) *hi = p; continue; }
        const char ch = (char)('A' + (p - *lo) * 23 / (*hi - *lo));
        int last = -1;
        for (uint32_t at = nt->tick - from, n = 0; at < full && n < RPIC_W; at += win, n++) {
            const int col = (int)((uint64_t)at * RPIC_W / full);
            if (col != last && (pic[col] == '.' || pic[col] < ch)) pic[col] = ch;
            last = col;
        }
    }
    return nc;
}

static int rpic_draw(seq8_instance_t *inst, int t, int c) {
    const seq8_track_t *tr = &inst->tracks[t];
    const drum_clip_t *dc = tr->pad_mode == PAD_MODE_DRUM ? tr->drum_clips[c] : NULL;
    char *pic = inst->rpic[t][c];
    const uint32_t full = song_content_steps(tr, c) * TICKS_PER_STEP;
    int lo = 127, hi = 0, read = 1;
    memset(pic, '.', RPIC_W);
    if (tr->pad_mode == PAD_MODE_AUDIO || (tr->pad_mode == PAD_MODE_DRUM && !dc) || !full) return read;
    for (int pass = 0; pass < 2; pass++) {
        if (dc) for (int l = 0; l < DRUM_LANES; l++) read += rpic_scan(&dl_r(dc, l)->clip, l, full, &lo, &hi, pass ? pic : NULL);
        else    read += rpic_scan(&tr->clips[c], -1, full, &lo, &hi, pass ? pic : NULL);
        if (lo > hi) break;
        if (hi < lo + 8) hi = lo + 8;
    }
    return read;
}

/* Every clip the song plays, as its picture. This runs inside an audio frame,
 * so one snapshot redraws RPIC_NOTES notes' worth and the next one goes on
 * from there: the rev moves once more, until every picture has been redrawn
 * since the last change. */
#define RPIC_NOTES 2048
static int remote_pics(seq8_instance_t *inst, char *out, int n, int out_len) {
    const song_t *s = &inst->song;
    uint8_t used[NUM_TRACKS][CLIP_SLOTS];
    memset(used, 0, sizeof(used));
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t] && i < SONG_SR_MAX; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const int c = SONG_RG_SLOT(r) >= 0 ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
            if (clip_idx_ok(c)) used[t][c] = 1;
        }
    const int all = NUM_TRACKS * CLIP_SLOTS;
    if (inst->rpic_rev != inst->rui_content_rev) {
        inst->rpic_rev = inst->rui_content_rev;
        inst->rpic_left = (uint16_t)all;
    }
    for (int cost = 0; inst->rpic_left && cost < RPIC_NOTES; inst->rpic_left--) {
        const int k = inst->rpic_at;
        inst->rpic_at = (uint16_t)((k + 1) % all);
        if (used[k / CLIP_SLOTS][k % CLIP_SLOTS]) cost += rpic_draw(inst, k / CLIP_SLOTS, k % CLIP_SLOTS);
    }
    if (inst->rpic_left) {
        rui_content(inst);
        inst->rpic_rev = inst->rui_content_rev;
    }
    for (int k = 0; k < all; k++) {
        const int t = k / CLIP_SLOTS, c = k % CLIP_SLOTS;
        if (!used[t][c] || n >= out_len - RPIC_W - 24) continue;
        n += snprintf(out + n, (size_t)(out_len - n), "%d:%d:%u:", t, c, (unsigned)song_content_steps(&inst->tracks[t], c));
        memcpy(out + n, inst->rpic[t][c][0] ? inst->rpic[t][c] : "................................", RPIC_W);
        n += RPIC_W;
        out[n++] = ';';
        out[n] = '\0';
    }
    return n;
}

/* What of the song changes without an edit, mixed into rui_live_check's hash:
 * playing or not, tracks taken off it, its loop, where it plays from. The
 * browser runs its position on from the last one sent, at the tempo: sent
 * again when that changes, and every 16 bars. */
static uint32_t song_remote_sig(const seq8_instance_t *inst, uint32_t h) {
    const song_t *s = &inst->song;
    const int run = s->run != SONG_OFF;
    const uint32_t v[] = { (uint32_t)run, s->off, (uint32_t)(s->loop_set | (s->loop_on << 1)), (uint32_t)s->loop_a,
                           (uint32_t)s->loop_b, run ? (uint32_t)s->origin : 0,   /* (a jump, a loop coming round) */
                           run ? song_pos(inst) / 256 : 0,
                           run ? (uint32_t)(inst->tracks[0].pfx.cached_bpm + 0.5) : 0 };
    for (unsigned k = 0; k < sizeof(v) / sizeof(v[0]); k++) h = (h ^ v[k]) * 16777619u;
    return h;
}

static int song_remote_snapshot(seq8_instance_t *inst, char *out, int n, int out_len) {
    const song_t *s = &inst->song;
    #define RAPP(...) do { if (n < out_len) n += snprintf(out + n, (size_t)(out_len - n), __VA_ARGS__); } while (0)
    RAPP(",\"rui_song\":\"%u:%d:%d:%u:%u\"", (unsigned)song_length(s), s->loop_set, s->loop_on,
         (unsigned)s->loop_a, (unsigned)s->loop_b);
    if (s->run == SONG_OFF) RAPP(",\"rui_song_pos\":\"0:0:0:0:0\"");
    else RAPP(",\"rui_song_pos\":\"1:%u:%d:%llu:%d\"", (unsigned)(s->enter ? s->from : song_pos(inst)), s->off,
              (unsigned long long)(inst->rui_frames * 1000ULL / 44100ULL),
              (int)(inst->tracks[0].pfx.cached_bpm * 100.0 + 0.5));
    RAPP(",\"rui_song_sr\":\"");
    for (int k = 0; k < s->sr_n && k < SONG_SR_MAX; k++) {
        const song_sr_t *w = &s->sr[k];
        RAPP("%d:%u:%u:%d:%d:%d;", w->id, (unsigned)w->start, (unsigned)w->len, w->flags, w->tracks, w->color);
    }
    RAPP("\",\"rui_song_rg\":\"");
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (t) RAPP("/");
        for (int i = 0; i < s->rg_n[t] && i < SONG_SR_MAX; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            RAPP("%u:%u:%u:%d:%d:%d;", (unsigned)sp.start, (unsigned)sp.len, (unsigned)r->off,
                 SONG_RG_SLOT(r), r->id, r->row);
        }
    }
    RAPP("\",\"rui_song_cs\":\"");
    if (n < out_len - 1) { int r = song_get_param(inst, "song_cs", out + n, out_len - n); if (r > 0) n += r; }
    RAPP("\",\"rui_song_pic\":\"");
    n = remote_pics(inst, out, n, out_len);
    RAPP("\"");
    #undef RAPP
    return n;
}
