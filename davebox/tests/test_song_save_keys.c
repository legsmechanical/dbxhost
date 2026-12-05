/* tests/test_song_save_keys.c — the song's save keys and readers.
 *   Lanes save as "sga"; an older file kept them under "sgp", the key a
 *   composite's part rows also use: either kind is read from its own value,
 *   both present or one alone, in either order.
 *   A song saved by a newer format ("sgv" past 3) is refused, not read as an
 *   empty song. A loop past the song's limit is not loaded.
 *   Numbers: a minus other than "-1", or a number too long, is malformed.
 *   song_src_<t>_<c> answers the clip a hidden row came from.
 *   A row only an undo step keeps is not written to the file. */
#include "song_test_util.h"

static char doc[SONG_BLOB_MAX], tmp[SONG_BLOB_MAX], saved[SONG_BLOB_MAX];

/* the value of key k in s ("…" string), or NULL */
static const char *val_of(const char *s, const char *k, char *out, size_t n) {
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":\"", k);
    const char *p = strstr(s, pat);
    if (!p) return NULL;
    p += strlen(pat);
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
    out[i] = '\0';
    return out;
}
/* s with `"k":"…"` cut out */
static void cut_key(char *s, const char *k) {
    char pat[32];
    snprintf(pat, sizeof pat, ",\"%s\":\"", k);
    char *p = strstr(s, pat);
    if (!p) return;
    char *e = strchr(p + strlen(pat), '"');
    memmove(p, e + 1, strlen(e + 1) + 1);
}
/* s with `ins` put right after its opening brace */
static void put_front(char *s, const char *ins) {
    snprintf(tmp, sizeof tmp, "{%s,%s", ins, s + 1);
    strcpy(s, tmp);
}
/* track t's region count, as song_rg_<t> reads it */
static int rg_count(hx_t *h, int t) {
    static song_rb_entry_t e[SONG_RB_MAX];
    return song_entries(h, t, e);
}
/* the song lanes as song_pa reads them: how many; *list gets "target,count;…" */
static int pa_lanes(hx_t *h, const char **list) {
    static char b[1024];
    b[0] = 0;
    hx_get_param(h, "song_pa", b, sizeof b);
    const char *p = strchr(b, '|');
    *list = p ? p + 1 : "";
    return atoi(b);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    const char *TG = "0:master_fx:fx1:cutoff";
    song_note(h, 1, 0, 0, 60);
    hx_set_param(h, "song_link", "0 1 0");
    hx_set_param(h, "song_link_done", "");
    { char v[96];
      snprintf(v, sizeof v, "%s 32 1000", TG); hx_set_param(h, "song_pa_set", v);
      snprintf(v, sizeof v, "%s 48 3000", TG); hx_set_param(h, "song_pa_set", v); }
    song_save_blob(I, song_blob);
    char lanes[256];
    HX_ASSERT(val_of(song_blob, "sga", lanes, sizeof lanes) && strchr(lanes, '|'), "the lanes are not saved as \"sga\"");
    HX_ASSERT(!strstr(song_blob, "\"sgp\":"), "setup: no parts");
    strcpy(saved, song_blob);

    /* ---- numbers ---- */
    {
        int a[3];
        HX_ASSERT(song_nums("-1 8 16", a, 3) == 3 && a[0] == -1 && a[1] == 8 && a[2] == 16, "\"-1 8 16\"");
        HX_ASSERT(song_nums("-12 5 4", a, 3) == 0 && a[0] == -2 && a[1] == -2 && a[2] == -2, "\"-12 5 4\" read as numbers");
        HX_ASSERT(song_nums("4294967312 1 0", a, 3) == 0 && a[0] == -2, "a number too long read (wrapped)");
        HX_ASSERT(song_nums("999999999 1", a, 2) == 2 && a[0] == 999999999, "nine digits");
        const int n0 = rg_count(h, 1);
        hx_set_param(h, "song_link", "-16 1 0");
        HX_ASSERT(rg_count(h, 1) == n0, "a negative position linked");
    }

    /* ---- song_src_ ---- */
    {
        char b[16];
        hx_set_param(h, "song_unique", "0");
        song_jobs_wait_n(h, 4000, 0);
        I->tracks[1].active_clip = 3;
        hx_set_param(h, "song_play", "0");
        hx_render(h, 4);
        const int c = I->tracks[1].active_clip;
        HX_ASSERT(c >= CLIP_HID0, "setup: on the copy");
        char k[32];
        snprintf(k, sizeof k, "song_src_1_%d", c);
        HX_ASSERT(hx_get_param(h, k, b, sizeof b) > 0 && atoi(b) == 3, "song_src_ of a hidden row: not the clip it came from");
        HX_ASSERT(hx_get_param(h, "song_src_1_5", b, sizeof b) > 0 && atoi(b) == 5, "song_src_ of a Session clip");
        HX_ASSERT(hx_get_param(h, "song_src_9_5", b, sizeof b) < 0 || atoi(b) < 0, "song_src_ of no track answered a clip");
        hx_set_param(h, "transport", "stop");
        song_flush(h);
    }

    /* ---- a row only an undo step keeps is not saved ---- */
    {
        int row = -1;
        {
            song_rb_entry_t e[SONG_RB_MAX];
            const int n = song_entries(h, 1, e);
            for (int i = 0; i < n; i++) if (e[i].slot < 0) row = e[i].row;   /* (slot -1: a copy) */
        }
        HX_ASSERT(row >= 0, "setup: a copy");
        char key[32];
        snprintf(key, sizeof key, "\"t1c%d_len\"", CLIP_HID0 + row);
        song_save_blob(I, song_blob);
        HX_ASSERT(strstr(song_blob, key), "setup: the copy saved");
        hx_set_param(h, "song_rm", "-1 0 16");
        song_jobs_wait_n(h, 4000, 0);
        HX_ASSERT(rg_count(h, 1) == 0 && ((I->song.ukeep[1] >> row) & 1u), "setup: removed, its row kept for Undo");   /* internal: no read-back says which rows an undo step keeps */
        song_save_blob(I, song_blob);
        HX_ASSERT(!strstr(song_blob, key), "a row only Undo keeps was saved");
    }

    hx_destroy(h);                                     /* (the harness drives one instance at a time) */

    strcpy(song_blob, saved);
    /* ---- an older file: "sgp" twice (parts first, then lanes; and the other order), or one alone ---- */
    for (int form = 0; form < 4; form++) {
        char parts[64], ins[400];
        snprintf(parts, sizeof parts, "\"sgp\":\"0.5\"");          /* track 1: rows 0 and 2 */
        strcpy(doc, song_blob);
        cut_key(doc, "sga");
        if (form == 0) { snprintf(ins, sizeof ins, "%s,\"sgp\":\"%s\"", parts, lanes); put_front(doc, ins); }
        if (form == 1) { snprintf(ins, sizeof ins, "\"sgp\":\"%s\",%s", lanes, parts); put_front(doc, ins); }
        if (form == 2) put_front(doc, parts);
        if (form == 3) { snprintf(ins, sizeof ins, "\"sgp\":\"%s\"", lanes); put_front(doc, ins); }
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *J = (seq8_instance_t *)h2->inst;
        song_load_blob(J, doc);
        const int id = pa_target_lookup(J, TG);
        const int want_lanes = form != 2, want_parts = form != 3;
        char m[96];
        snprintf(m, sizeof m, "an older file (form %d): the lanes", form);
        {
            const char *pl;
            const int nl = pa_lanes(h2, &pl);
            char want[64];
            snprintf(want, sizeof want, "%s,2;", TG);
            HX_ASSERT(want_lanes ? (id >= 0 && song_pa_holds(J, id) && nl == 1 && !strcmp(pl, want)) : nl == 0, m);
        }
        snprintf(m, sizeof m, "an older file (form %d): the parts' rows (%llu)", form, (unsigned long long)J->song.prows[1]);   /* internal: no read-back of the parts' rows */
        HX_ASSERT(J->song.prows[0] == 0 && J->song.prows[1] == (want_parts ? 5u : 0u), m);   /* internal: no read-back of the parts' rows */
        hx_destroy(h2);
    }

    /* ---- a newer song format is refused ---- */
    {
        strcpy(doc, song_blob);
        char *v = strstr(doc, "\"sgv\":3");
        HX_ASSERT(v, "setup: sgv");
        v[6] = '4';
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *J = (seq8_instance_t *)h2->inst;
        song_load_blob(J, doc);
        song_rb_region_t w[SONG_RB_MAX];
        HX_ASSERT(J->state_version_mismatch == 2 && song_regions(h2, w) == 0, "a newer song format was read (as an empty song)");
        hx_destroy(h2);
    }

    /* ---- a loop past the limit is not loaded ---- */
    {
        strcpy(doc, song_blob);
        char ins[64];
        snprintf(ins, sizeof ins, "\"sgl\":\"1:0:%u\"", (unsigned)SONG_MAX_STEPS + 16);
        cut_key(doc, "sgl");
        put_front(doc, ins);
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *J = (seq8_instance_t *)h2->inst;
        song_load_blob(J, doc);
        {
            const song_dg_t d = song_dg(h2);
            HX_ASSERT(!d.loop_set && !d.loop_on, "a loop past the song's limit loaded");
        }
        snprintf(ins, sizeof ins, "\"sgl\":\"1:0:%u\"", (unsigned)SONG_MAX_STEPS);
        strcpy(doc, song_blob); cut_key(doc, "sgl"); put_front(doc, ins);
        hx_destroy(h2);
        h2 = hx_create(NULL);
        J = (seq8_instance_t *)h2->inst;
        song_load_blob(J, doc);
        {
            const song_dg_t d = song_dg(h2);
            HX_ASSERT(d.loop_set && d.loop_b == SONG_MAX_STEPS, "a loop to the song's limit did not load");
        }
        hx_destroy(h2);
    }

    printf("PASS: the song's save keys and readers\n");
    return 0;
}
