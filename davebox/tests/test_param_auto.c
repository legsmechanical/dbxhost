/* tests/test_param_auto.c — the per-parameter automation store (Front 3, P1).
 *
 * Covers the store's contract: writes land, the clear gestures reach exactly
 * what they should, a full store REPORTS rather than dropping silently, and
 * automation persists as a section of the project's one state file — surviving
 * a reload, and absent when the project has none. (The curve model is
 * test_param_auto_eval.c.) */
/* ⚠ Track 0 is a DRUM track in a fresh instance, and a drum lane runs on its
 * own cycle off the master clock (2026-09-25) — not on the clip tick these
 * cases hand in. They are about the clip-clock path, so track 0 is made
 * melodic first; the drum cycle has its own test (test_param_auto_drum_cycle). */
#include "harness.h"
#include <string.h>
#include <stdio.h>
#include <unistd.h>

static int ok_count = 0;
#define OK(msg) do { printf("  ok   — %s\n", msg); ok_count++; } while (0)

/* The store is only reachable through set_param/get_param, like the device. */
static void pa_set(hx_t *h, int t, int c, const char *tgt, int tick, int val) {
    char k[64], v[128];
    snprintf(k, sizeof(k), "t%d_pa_set", t);
    snprintf(v, sizeof(v), "%d %s %d %d", c, tgt, tick, val);
    hx_set_param(h, k, v);
}

static int pa_list(hx_t *h, char *buf, int len) {
    return hx_get_param(h, "pa_list", buf, len);
}

/* Count entries in a pa_list dump. */
static int list_count(const char *s) {
    int n = 0;
    for (const char *p = s; *p; p++) if (*p == '\n') n++;
    return n;
}

int main(void) {
    char buf[8192];

    /* ---- writes, and what the readback reports ---------------------- */
    {
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        HX_ASSERT(h, "create failed");
        pa_set(h, 1, 2, "0:fx1:cutoff", 0, 4000);
        pa_set(h, 1, 2, "0:fx1:cutoff", 48, 9000);
        pa_set(h, 1, 2, "cc:74", 0, 100);

        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 2, "two entries expected");
        HX_ASSERT(strstr(buf, "1 2 9 2 0:fx1:cutoff"), "chain entry: track clip flags count target (9 = ACTIVE | WRAP_RESET, the new-lane default)");
        HX_ASSERT(strstr(buf, "1 2 9 1 cc:74"), "midi entry listed alongside it");
        OK("a write creates an entry keyed by its target, and pa_list reports it in one read");

        /* Same tick twice replaces rather than appends — a knob held still
         * during recording must not grow the store without bound. */
        pa_set(h, 1, 2, "0:fx1:cutoff", 48, 12000);
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, "1 2 9 2 0:fx1:cutoff"), "point count unchanged after rewriting a tick");
        OK("rewriting an existing tick replaces the point");

        /* Distinct targets are distinct automation; distinct clips too. */
        pa_set(h, 1, 3, "0:fx1:cutoff", 0, 1);
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 3, "same target in another clip is its own entry");
        OK("entries are per (track, clip, target)");
        hx_destroy(h);
    }

    /* ---- a chain REORDER: targets follow their module ---------------- */
    {
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        pa_set(h, 0, 0, "2:fx1:cutoff", 0, 100);   /* slot 2, the module at fx1 */
        pa_set(h, 0, 0, "2:fx3:mix", 0, 200);      /* slot 2, the module at fx3 */
        pa_set(h, 1, 0, "5:fx1:cutoff", 0, 300);   /* ANOTHER slot's fx1 */
        pa_set(h, 0, 0, "2:synth:gain", 0, 400);   /* the synth — not an FX position */
        /* The host moved slot 2's fx1 to fx3: fx2 and fx3 shift up one. */
        hx_set_param(h, "t0_pa_fx_move", "2 1 3");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, " 2:fx3:cutoff"), "the fx1 module's lane now names fx3");
        HX_ASSERT(strstr(buf, " 2:fx2:mix"), "the fx3 module's lane now names fx2");
        HX_ASSERT(!strstr(buf, " 2:fx1:cutoff"), "no lane still names the old position");
        HX_ASSERT(strstr(buf, " 5:fx1:cutoff"), "another slot's fx1 is untouched");
        HX_ASSERT(strstr(buf, " 2:synth:gain"), "the synth's lane is untouched");
        HX_ASSERT(list_count(buf) == 4, "a move renames lanes, it never adds or drops one");
        OK("pa_fx_move renames the slot's fxN targets to follow their modules, and nothing else");

        /* Round trip: moving back restores every name exactly. */
        hx_set_param(h, "t0_pa_fx_move", "2 3 1");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, " 2:fx1:cutoff") && strstr(buf, " 2:fx3:mix"), "the inverse move restores the names");
        /* Refused values change nothing. */
        hx_set_param(h, "t0_pa_fx_move", "2 2 2");
        hx_set_param(h, "t0_pa_fx_move", "2 0 5");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, " 2:fx1:cutoff") && strstr(buf, " 2:fx3:mix"), "a same-position or out-of-range move renames nothing");
        OK("the inverse move restores the names; refused moves change nothing");
        hx_destroy(h);
    }
    /* ---- a BUS reorder: bus-FX targets follow, whatever their lead field -- */
    {
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        pa_set(h, 0, 0, "0:move_fx:2:fx1:cutoff", 0, 100);
        pa_set(h, 1, 0, "4:move_fx:2:fx2:mix", 0, 200);    /* same bus, another lead field */
        pa_set(h, 0, 0, "0:move_fx:3:fx1:cutoff", 0, 300); /* ANOTHER Move bus */
        pa_set(h, 0, 0, "0:fx1:cutoff", 0, 400);           /* slot 0's CHAIN fx1 — not the bus */
        pa_set(h, 0, 0, "0:master_fx:fx1:room", 0, 500);
        hx_set_param(h, "t0_pa_fx_move", "move_fx:2: 1 2");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, " 0:move_fx:2:fx2:cutoff") && strstr(buf, " 4:move_fx:2:fx1:mix"), "bus 2's lanes swapped with their modules");
        HX_ASSERT(strstr(buf, " 0:move_fx:3:fx1:cutoff"), "another Move bus is untouched");
        HX_ASSERT(strstr(buf, " 0:fx1:cutoff"), "the slot-0 CHAIN target is untouched by a bus move");
        HX_ASSERT(strstr(buf, " 0:master_fx:fx1:room"), "the master bus is untouched");
        hx_set_param(h, "t0_pa_fx_move", "master_fx: 1 3");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, " 0:master_fx:fx3:room"), "a master-bus move renames master targets");
        HX_ASSERT(strstr(buf, " 0:fx1:cutoff"), "…and still not the slot chain");
        OK("a bus move renames that bus's fxN targets (any lead field) and nothing else");
        hx_destroy(h);
    }

    /* ---- the clear gestures ----------------------------------------- */
    {
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        pa_set(h, 0, 0, "0:fx1:cutoff", 0, 100);
        pa_set(h, 0, 0, "0:fx1:cutoff", 24, 200);
        pa_set(h, 0, 0, "0:fx2:mix", 24, 300);
        pa_set(h, 0, 0, "cc:1", 96, 400);

        /* Delete + step: everything automated at that tick span, across
         * parameters — one gesture, not one per knob. */
        hx_set_param(h, "t0_pa_clear_step", "0 20 30");
        pa_list(h, buf, sizeof(buf));
        /* A lane is an envelope from its start point on (the point written
         * at its window start with its first point): deleting its only lock
         * leaves that, flat. */
        HX_ASSERT(strstr(buf, "0 0 9 1 0:fx2:mix"), "fx2:mix's lock was in the span: only its start point is left");
        HX_ASSERT(strstr(buf, "0 0 9 1 0:fx1:cutoff"), "cutoff keeps its out-of-span point");
        HX_ASSERT(strstr(buf, "cc:1"), "a parameter automated elsewhere is untouched");
        OK("Delete+step clears every parameter's points in the span, and only there");

        /* Delete + knob touch: all of ONE parameter's automation. */
        hx_set_param(h, "t0_pa_clear_key", "0 0:fx1:cutoff");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(!strstr(buf, "0:fx1:cutoff"), "cleared parameter is gone entirely");
        HX_ASSERT(strstr(buf, "cc:1"), "its neighbour survives");
        OK("Delete+knob clears one parameter's automation, whole");

        hx_set_param(h, "t0_pa_clear", "0");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "clip cleared");
        OK("clearing the clip clears all of its automation");
        hx_destroy(h);
    }

    /* ---- deactivate keeps the data ---------------------------------- */
    {
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        pa_set(h, 0, 0, "cc:7", 0, 500);
        hx_set_param(h, "t0_pa_active", "0 cc:7 0");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, "0 0 8 1 cc:7"), "ACTIVE cleared (8 = Wrap: Reset left alone), entry and its point kept");
        hx_set_param(h, "t0_pa_active", "0 cc:7 1");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, "0 0 9 1 cc:7"), "reactivates");
        OK("Mute+knob deactivates WITHOUT deleting — the distinction the spec draws");
        hx_destroy(h);
    }

    /* ---- every limit must SAY so, not drop silently ------------------ */
    {
        char full[8];
        /* The TARGET table (distinct parameters project-wide) fills first at
         * PA_MAX_TARGETS — which is why an earlier version of this test, that
         * only wrote distinct targets, never reached the other two limits. */
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        char tgt[32];
        for (int i = 0; i < PA_MAX_TARGETS + 8; i++) {
            snprintf(tgt, sizeof(tgt), "0:fx1:p%d", i);
            pa_set(h, 0, 0, tgt, 0, 100);
        }
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '2', "running out of distinct targets must be reported AS the target table (reason 2)");
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '0', "reading the flag clears it");
        OK("the target table reports when it is full, with its reason, and the flag clears on read");

        /* ⚠ THE 2026-09-05 BUG: targets were NEVER freed within a project, so a
         * session of record / clear / record-something-else filled the 64 and
         * every new parameter was refused, project-wide. Clearing the clip that
         * held them must give the names back. */
        hx_set_param(h, "t0_pa_clear", "0");
        pa_set(h, 0, 0, "0:fx1:after_clear", 0, 100);
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '0', "after clearing the clip, a NEW target is accepted again (targets gc)");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, "0:fx1:after_clear") != NULL, "...and it is really there");
        OK("clear-all frees the target names its lanes held");
        hx_destroy(h);

        /* A ZOMBIE (a retired lane: used, no points) must not hold the pool
         * hostage: when the pool is full a zombie is evicted for a new lane.
         * 640 lanes from 40 targets (the target table stays under 64). */
        h = hx_create(NULL);
        for (int t = 0; t < NUM_TRACKS; t++)
            for (int c = 0; c < NUM_CLIPS; c++) {
                snprintf(tgt, sizeof(tgt), "%d:fx1:a", t);
                pa_set(h, t, c, tgt, 0, 100);                  /* 8 x 16 = 128 */
            }
        for (char g = 'b'; g <= 'e'; g++)
            for (int t = 0; t < NUM_TRACKS; t++)
                for (int c = 0; c < NUM_CLIPS; c++) {
                    snprintf(tgt, sizeof(tgt), "%d:fx1:%c", t, g);
                    pa_set(h, t, c, tgt, 0, 100);              /* + 4 x 128 = 640 */
                }
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '0', "640 lanes fit exactly");
        pa_set(h, 1, 5, "1:fx1:z", 0, 100);
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '1', "the 641st lane is refused, and says it is the POOL (reason 1)");
        /* Retire one (Delete + knob touch): it stays as a zombie until the audio
         * thread has put the parameter back to rest — render so it does. */
        hx_set_param(h, "t0_pa_clear_key", "0 0:fx1:a");
        hx_render(h, 2);
        pa_set(h, 1, 5, "1:fx1:z", 0, 100);
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '0', "a full pool evicts a zombie for a new lane instead of refusing");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, "1 5 9 1 1:fx1:z") != NULL, "...and the new lane is there");
        OK("a full pool reuses a retired lane");
        hx_destroy(h);
        h = hx_create(NULL);

        /* The ENTRY pool: ONE target per track automated in every clip, so
         * the target table stays small and the pool is what runs out. (One
         * target across tracks is not allowed — see ownership below.) */
        h = hx_create(NULL);
        for (int t = 0; t < NUM_TRACKS; t++)
            for (int c = 0; c < NUM_CLIPS; c++) {
                snprintf(tgt, sizeof(tgt), "%d:fx1:cutoff", t);
                pa_set(h, t, c, tgt, 0, 100);              /* 8 x 16 = 128 entries */
            }
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '0', "128 entries must FIT — the pool is 640");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == NUM_TRACKS * NUM_CLIPS, "all of them present");
        OK("one parameter automated in every clip of every track fits");
        hx_destroy(h);

        /* OWNERSHIP: a target belongs to the first track that automates it.
         * Two tracks driving one parameter would fight every tick and spend
         * the push budget doing it. The store refuses and names the owner. */
        h = hx_create(NULL);
        pa_set(h, 2, 0, "1:fx1:cutoff", 0, 100);
        hx_get_param(h, "pa_owner 1:fx1:cutoff", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "2"), "pa_owner names the track that automated it first");
        hx_get_param(h, "pa_owner 1:fx1:nothing", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "-1"), "an unautomated target has no owner");
        pa_set(h, 5, 3, "1:fx1:cutoff", 0, 200);            /* another track tries */
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 1 && strstr(buf, "2 0 "), "the second track's write is REFUSED");
        hx_get_param(h, "pa_owner_conflict", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "3"), "and reported as owner+1 (track 2 -> 3)");
        hx_get_param(h, "pa_owner_conflict", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "0"), "the report clears on read");
        pa_set(h, 2, 7, "1:fx1:cutoff", 0, 300);            /* the owner, another clip */
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 2, "the owner may automate it in any clip");
        OK("⚠ one target, one track: a second track's write is refused and the owner named");

        /* ...and ownership ends with the automation. A deleted lane is kept as
         * a retired entry (it remembers the rest value), which nothing lists —
         * it used to go on owning the target, so another track was refused
         * "already automated by track 3" with nothing on track 3 to delete. */
        hx_set_param(h, "t2_pa_clear_key", "0 1:fx1:cutoff");
        hx_get_param(h, "pa_owner 1:fx1:cutoff", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "2"), "control: still owned while one of the owner's lanes remains");
        hx_set_param(h, "t2_pa_clear_key", "7 1:fx1:cutoff");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "control: both lanes are gone from the list");
        hx_get_param(h, "pa_owner 1:fx1:cutoff", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "-1"), "a target whose automation was all deleted has no owner");
        pa_set(h, 5, 3, "1:fx1:cutoff", 0, 200);
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 1 && strstr(buf, "5 3 "), "another track may now automate it");
        hx_get_param(h, "pa_owner 1:fx1:cutoff", buf, sizeof(buf));
        HX_ASSERT(!strcmp(buf, "5"), "and becomes the owner");
        OK("a deleted lane gives the target up");
        hx_destroy(h);

        /* The POINT cap within one entry. */
        h = hx_create(NULL);
        for (int i = 0; i < PA_ENTRY_POINTS + 16; i++)
            pa_set(h, 0, 0, "cc:74", i, 1000 + i);
        hx_get_param(h, "pa_store_full", full, sizeof(full));
        HX_ASSERT(full[0] == '3', "running past an entry's point cap must be reported AS the lane's cap (reason 3)");
        OK("a recording that outgrows one parameter's point cap is REPORTED");
        hx_destroy(h);
    }

    /* ---- a target that would break the file is refused at the door ---- */
    {
        /* A target is written verbatim into a JSON string. One containing a
         * quote or a brace truncates the object, and the parse of the WHOLE
         * section then fails — losing every automation in the project, not just
         * this entry. Demonstrated before the fix: two such entries stored fine
         * and the reload came back completely empty. */
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        pa_set(h, 0, 0, "0:fx1:cu}t", 0, 100);
        pa_set(h, 0, 0, "a\"b", 0, 100);
        pa_set(h, 0, 0, "back\\slash", 0, 100);
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "a target that cannot survive the file is not stored");
        pa_set(h, 0, 0, "0:fx1:cutoff", 0, 100);
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 1, "an ordinary target still works");
        /* A space is NOT in that class: the key format is space-separated, so
         * the parser ends the target there and "has space" arrives as "has" —
         * a legal target, stored as one. */
        pa_set(h, 0, 0, "has space", 0, 100);
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 2 && strstr(buf, " has 0 0 100\n"), "a space ends the target, it does not poison it (loop_len, the rate code and the scale follow it)");
        OK("⚠ a target carrying JSON metacharacters is REFUSED, not stored and later lost");
        hx_destroy(h);
    }

    /* ---- an automation edit is a STATE edit -------------------------- */
    {
        /* Automation lives in the state file, so a write must mark the state
         * dirty or the deferred save never runs and the work survives only a
         * clean suspend — lost on a crash or a kill. */
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        char dirty[8], sink[4096];
        hx_get_param(h, "state_full", sink, sizeof(sink));      /* consume dirty */
        hx_get_param(h, "state_dirty", dirty, sizeof(dirty));
        HX_ASSERT(dirty[0] == '0', "clean to start");
        pa_set(h, 0, 0, "cc:74", 0, 5000);
        hx_get_param(h, "state_dirty", dirty, sizeof(dirty));
        HX_ASSERT(dirty[0] == '1', "an automation write must dirty the state");
        OK("⚠ an automation edit marks the state dirty — otherwise it never autosaves");
        hx_destroy(h);
    }

    /* ---- the project lifecycle --------------------------------------- */
    {
        char dir[128], state[192], cmd[256];
        snprintf(dir, sizeof(dir), "/tmp/hx_pl_%d", (int)getpid());
        snprintf(cmd, sizeof(cmd), "mkdir -p %s", dir);
        if (system(cmd)) { printf("FAIL: mkdir\n"); return 1; }
        snprintf(state, sizeof(state), "%s/seq8sa-state.json", dir);

        /* Clear Session writes the {"v":0} sentinel. Automation must go with
         * the notes — it used to survive, because it lived in a second file
         * that the sentinel knew nothing about. */
        FILE *f = fopen(state, "w"); HX_ASSERT(f, "fixture"); fprintf(f, "{\"v\":0}"); fclose(f);
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        pa_set(h, 0, 0, "cc:74", 0, 5000);
        { seq8_instance_t *in = (seq8_instance_t *)h->inst;
          strncpy(in->state_path, state, sizeof(in->state_path) - 1);
          seq8_load_state(in); }
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "Clear Session clears automation too");
        OK("⚠ Clear Session takes the automation with it");
        hx_destroy(h);

        /* An incompatible state version: the notes are not loaded, so the
         * automation must not be either. */
        f = fopen(state, "w"); HX_ASSERT(f, "fixture");
        fprintf(f, "{\"v\":30,\"pa\":[{\"t\":0,\"c\":0,\"k\":\"cc:9\",\"f\":1,\"p\":\"0:99;\"}]}");
        fclose(f);
        h = hx_create(NULL);
        { seq8_instance_t *in = (seq8_instance_t *)h->inst;
          strncpy(in->state_path, state, sizeof(in->state_path) - 1);
          seq8_load_state(in); }
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "no automation from a state we refused to load");
        OK("⚠ an incompatible project brings no automation with it");
        hx_destroy(h);

        /* An unknown SECTION version is left alone rather than parsed by this
         * version's rules, which would produce plausible garbage. */
        f = fopen(state, "w"); HX_ASSERT(f, "fixture");
        fprintf(f, "{\"v\":36,\"pav\":99,\"pa\":[{\"t\":0,\"c\":0,\"k\":\"cc:9\",\"f\":1,\"p\":\"0:99;\"}]}");
        fclose(f);
        h = hx_create(NULL);
        { seq8_instance_t *in = (seq8_instance_t *)h->inst;
          strncpy(in->state_path, state, sizeof(in->state_path) - 1);
          seq8_load_state(in); }
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "a newer automation format is skipped, not misread");
        OK("an unknown automation section version is skipped rather than misparsed");
        hx_destroy(h);

        snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
        if (system(cmd)) { /* best effort */ }
    }

    /* ---- persistence: a section of the ONE project file -------------- */
    {
        char dir[128], state[192], autof[192];
        snprintf(dir, sizeof(dir), "/tmp/hx_pa_%d", (int)getpid());
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "mkdir -p %s", dir);
        if (system(cmd)) { printf("FAIL: mkdir\n"); return 1; }
        snprintf(state, sizeof(state), "%s/seq8sa-state.json", dir);
        snprintf(autof, sizeof(autof), "%s/seq8sa-auto.json", dir);

        hx_t *h = hx_create(NULL);

        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        hx_set_param(h, "state_path", state);
        hx_set_param(h, "t2_pa_rest", "5 1:synth:filter 4321");   /* the resting value */
        pa_set(h, 2, 5, "1:synth:filter", 12, 7777);
        hx_set_param(h, "t2_pa_wrap", "5 1:synth:filter 0");      /* Carry: off the default */
        hx_set_param(h, "save", "1");

        FILE *fp = fopen(state, "r");
        HX_ASSERT(fp, "state file written");
        char fbuf[65536] = {0};
        size_t got = fread(fbuf, 1, sizeof(fbuf) - 1, fp);
        fclose(fp);
        HX_ASSERT(got > 0, "state file not empty");
        HX_ASSERT(strstr(fbuf, "1:synth:filter"), "automation is IN the project state file");
        HX_ASSERT(strstr(fbuf, "0:4321;12:7777;"), "the start point (the resting value) and the point");
        HX_ASSERT(strstr(fbuf, "\"pk\":[{\"k\":\"1:synth:filter\",\"v\":4321}]"), "the resting value is saved");
        HX_ASSERT(!fopen(autof, "r"), "and NOT in a second file beside it");
        OK("automation is a section of the one project file, not a sidecar");

        /* Reload: it comes back with the project, in one load. */
        hx_destroy(h);
        h = hx_create(NULL);
        {   /* Load the way test_state_roundtrip does: point the instance at the
             * file and load. (The state_load KEY rebuilds the path from a uuid
             * under the device's own root, which a test cannot write to.) */
            seq8_instance_t *in2 = (seq8_instance_t *)h->inst;
            strncpy(in2->state_path, state, sizeof(in2->state_path) - 1);
            seq8_load_state(in2);
        }
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(strstr(buf, "2 5 1 2 1:synth:filter"), "entry, flags (active, Wrap: Carry) and count restored");
        {   seq8_instance_t *in2 = (seq8_instance_t *)h->inst;
            int id = pa_target_lookup(in2, "1:synth:filter");
            HX_ASSERT(id >= 0 && ((in2->pa_knob_valid >> id) & 1u) && in2->pa_knob[id] == 4321,
                      "the resting value comes back with it"); }
        OK("it reloads with the project, flags and resting value and all");

        /* A project with no automation must leave the store EMPTY rather than
         * inheriting the previous project's. */
        hx_destroy(h);
        h = hx_create(NULL);
        pa_set(h, 0, 0, "cc:9", 0, 1);
        char plain[192];
        snprintf(plain, sizeof(plain), "%s/other-state.json", dir);
        FILE *pf = fopen(plain, "w");
        HX_ASSERT(pf, "fixture");
        fprintf(pf, "{\"v\":36,\"playing\":0}");
        fclose(pf);
        {   seq8_instance_t *in3 = (seq8_instance_t *)h->inst;
            strncpy(in3->state_path, plain, sizeof(in3->state_path) - 1);
            seq8_load_state(in3);
        }
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "a project with no automation has NONE");
        OK("⚠ loading a project without automation clears the last one's, never inherits it");

        snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
        if (system(cmd)) { /* best effort */ }
        hx_destroy(h);
    }

    /* ---- the dispatcher contract ------------------------------------ */
    {
        /* An UNKNOWN pa_ key must be CONSUMED, not passed on. sp_track_misc is
         * dispatched after this handler and its tail is unconditional: it hands
         * the sub-op to pfx_set AND bumps the remote-UI revision. For a name
         * beginning "pa_" the pfx_set itself is inert (nothing matches), so the
         * REV BUMP is the observable consequence — a stray key would announce a
         * content change to the browser that never happened, costing a resync.
         * That is what this pins; the pfx_set half only bites a sub-op whose
         * name collides with a play-effects parameter, which is why an earlier
         * version of this check passed against a handler that did fall
         * through. */
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t0_pad_mode", "0");   /* melodic: see the note at the top */
        char rev_before[32] = {0}, rev_after[32] = {0};
        hx_get_param(h, "rui_rev", rev_before, sizeof(rev_before));
        hx_set_param(h, "t0_pa_nonsense", "0 0:fx1:x 1 1");
        hx_get_param(h, "rui_rev", rev_after, sizeof(rev_after));
        HX_ASSERT(!strcmp(rev_before, rev_after),
                  "an unknown pa_ key must not fall through to the catch-all's rev bump");
        pa_list(h, buf, sizeof(buf));
        HX_ASSERT(list_count(buf) == 0, "and must not create an entry either");
        OK("⚠ an unrecognised pa_ key is CONSUMED, not passed to the pfx catch-all");
        hx_destroy(h);
    }

    printf("PASS: test_param_auto (%d checks)\n", ok_count);
    return 0;
}
