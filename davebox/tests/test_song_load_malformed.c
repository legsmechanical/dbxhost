/* tests/test_song_load_malformed.c — a song read from a damaged or hand-edited
 * file keeps what it can and drops the rest, never loading past its limits:
 *   - an entry naming hidden row 64 (there are 64: 0…63), a link to clip 17
 *     (there are 16), or a span past the song's last step is dropped, and the
 *     entries around it load;
 *   - an entry cut off mid-field stops the reading there: what came before
 *     stays, nothing after it is read;
 *   - recorded mutes and solos: an event for a track past 8, or one out of
 *     step order, ends the list there (the store relies on the order); a
 *     malformed base loads no events at all.
 * Every one loads as a project (no version refusal), with its clips. */
#include "song_test_util.h"

static char base[SONG_BLOB_MAX], doc[SONG_BLOB_MAX], tmp[SONG_BLOB_MAX];

/* s with the value of `"k":"…"` replaced by v (the key put in front if absent) */
static void set_key(char *s, const char *k, const char *v) {
    char pat[32];
    snprintf(pat, sizeof pat, ",\"%s\":\"", k);
    char *p = strstr(s, pat);
    if (p) {
        char *e = strchr(p + strlen(pat), '"');
        memmove(p, e + 1, strlen(e + 1) + 1);
    }
    snprintf(tmp, sizeof tmp, "{\"%s\":\"%s\",%s", k, v, s + 1);
    strcpy(s, tmp);
}
static int entries(hx_t *h, int t) {
    static song_rb_entry_t e[SONG_RB_MAX];
    return song_entries(h, t, e);
}

/* load `doc`; return its instance (the caller destroys it) */
static hx_t *load(void) {
    hx_t *h = hx_create(NULL);
    song_load_blob((seq8_instance_t *)h->inst, doc);
    return h;
}

int main(void) {
    char m[200], sgr[160];
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60);
        song_note(h, 1, 1, 0, 62);
        hx_set_param(h, "song_link", "0 1 0");  hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_link", "16 1 1"); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_link", "32 1 0"); hx_set_param(h, "song_link_done", "");
        song_save_blob(I, base);
        HX_ASSERT(strstr(base, "\"sgv\":4") && strstr(base, "\"sgr\":"), "setup: a song saved");
        hx_destroy(h);
    }
    /* three linked regions on track 1: clip A at 0, clip B at 16, clip A at 32 */
    const char *W = "1:0:16:0;2:16:16:0;3:32:16:0";
    const char *E0 = "1:0:16:0:255:1:1", *E2 = "1:32:16:0:255:1:3";

    /* ---- control: the three load ---- */
    strcpy(doc, base); set_key(doc, "sgw", W);
    snprintf(sgr, sizeof sgr, "%s;1:16:16:0:255:2:2;%s", E0, E2); set_key(doc, "sgr", sgr);
    {
        hx_t *h = load();
        seq8_instance_t *J = (seq8_instance_t *)h->inst;
        HX_ASSERT(J->state_version_mismatch == 0 && entries(h, 1) == 3, "control: three entries");
        HX_ASSERT(J->tracks[1].clips[0].length > 0, "control: the clips loaded");
        hx_destroy(h);
    }

    /* ---- one bad entry between two good ones: dropped, the others load ---- */
    static const char *const BAD[] = {
        "1:16:16:0:64:0:2",                       /* a unique entry on row 64 */
        "1:16:16:0:255:17:2",                     /* a link to clip 17 */
        "9:16:16:0:255:2:2",                      /* track 9 */
        "1:16:0:0:255:2:2",                       /* no length */
    };
    for (unsigned k = 0; k < sizeof BAD / sizeof BAD[0]; k++) {
        strcpy(doc, base); set_key(doc, "sgw", W);
        snprintf(sgr, sizeof sgr, "%s;%s;%s", E0, BAD[k], E2); set_key(doc, "sgr", sgr);
        hx_t *h = load();
        seq8_instance_t *J = (seq8_instance_t *)h->inst;
        snprintf(m, sizeof m, "\"%s\": %d entries (want 2: the bad one dropped), refused %d", BAD[k], entries(h, 1), J->state_version_mismatch);
        HX_ASSERT(J->state_version_mismatch == 0 && entries(h, 1) == 2, m);
        snprintf(m, sizeof m, "\"%s\": the store holds %d regions on track 1 (want 2)", BAD[k], (int)J->song.rg_n[1]);
        HX_ASSERT(J->song.rg_n[1] == 2, m);   /* internal: the store itself, not its read-back (song.rg_n) */
        for (int i = 0; i < J->song.rg_n[1]; i++)
            HX_ASSERT(SONG_RG_LINKED(&J->song.rg[1][i]) || J->song.rg[1][i].row < SONG_ROWS, "a region names a row past the last");
        hx_destroy(h);
    }

    /* ---- a span past the song's last step ---- */
    {
        char past[64];
        snprintf(past, sizeof past, "1:%u:16:0:255:2:2", (unsigned)SONG_MAX_STEPS - 8);
        strcpy(doc, base); set_key(doc, "sgw", "1:0:16:0");
        snprintf(sgr, sizeof sgr, "%s;%s", E0, past); set_key(doc, "sgr", sgr);
        hx_t *h = load();
        snprintf(m, sizeof m, "an entry past the last step loaded (%d entries)", entries(h, 1));
        HX_ASSERT(entries(h, 1) == 1, m);
        hx_destroy(h);
    }

    /* ---- cut off mid-entry: what came before stays, nothing after is read ---- */
    strcpy(doc, base); set_key(doc, "sgw", W);
    snprintf(sgr, sizeof sgr, "%s;1:16:1;%s", E0, E2); set_key(doc, "sgr", sgr);
    {
        hx_t *h = load();
        seq8_instance_t *J = (seq8_instance_t *)h->inst;
        snprintf(m, sizeof m, "a cut entry: %d entries (want 1: the one before it)", entries(h, 1));
        HX_ASSERT(J->state_version_mismatch == 0 && entries(h, 1) == 1, m);
        hx_destroy(h);
    }

    /* ---- recorded mutes and solos ---- */
    static const struct { const char *v; int n; const char *what; } MS[] = {
        { "0.0|4:5;8:9;",   2, "control: two events" },
        { "0.0|4:5;8:32;",  1, "track 8 (bits 32): the list ends there" },
        { "0.0|8:5;4:9;",   1, "out of step order: the list ends there" },
        { "0.0|4:5;8:",     1, "cut mid-event: the one before stays" },
        { "x|4:5;",         0, "a malformed base: no events" },
        { "0.256|4:5;",     0, "a solo base past 8 tracks: no events" },
    };
    for (unsigned k = 0; k < sizeof MS / sizeof MS[0]; k++) {
        strcpy(doc, base); set_key(doc, "sgm", MS[k].v);
        hx_t *h = load();
        seq8_instance_t *J = (seq8_instance_t *)h->inst;
        snprintf(m, sizeof m, "sgm \"%s\": %d events, want %d (%s)", MS[k].v, J->song.ms_n, MS[k].n, MS[k].what);   /* internal: no read-back of the recorded events' count */
        HX_ASSERT(J->state_version_mismatch == 0 && J->song.ms_n == MS[k].n, m);
        hx_destroy(h);
    }

    printf("PASS: a damaged song loads what it can and drops the rest, within its limits\n");
    return 0;
}
