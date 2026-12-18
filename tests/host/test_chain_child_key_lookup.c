/*
 * A rack's per-instance keys are typed by the chain.
 *
 * A module that declares a rack of instances once -- a ui_hierarchy level with
 * `child_count` plus `child_prefix` or `child_key_template` -- names each
 * instance's parameters from that rule (`pad3_x`, `p02_decay`). The editor
 * writes those keys; the chain's metadata table only holds the BASE keys the
 * level declares (`x`, `decay`). find_param_by_key used to answer NULL for
 * every instance key, so an LFO or modulation target on a rack child had no
 * range, a knob mapping had no type and a value was printed unformatted.
 *
 * Upstream Schwung 1.10 resolves them through the level's template
 * (chain_params.c, #553). This runs the real chain_params.c against a module
 * directory written here, on every position kind the fork has: the synth,
 * all FOUR audio FX positions (fx3/fx4 are this fork's) and both MIDI FX.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "chain_internal.h"

void chain_log(const char *msg) { (void)msg; }
int chain_mod_refresh_target_param_cache(chain_instance_t *inst, const char *target) {
    (void)inst; (void)target; return 0;
}
/* The knob path in chain_params.c links against the modulation bus; nothing
 * here is modulated. */
int chain_mod_is_target_active(chain_instance_t *inst, const char *target, const char *param) {
    (void)inst; (void)target; (void)param; return 0;
}
void chain_mod_update_base_from_set_param(chain_instance_t *inst, const char *target,
                                          const char *param, const char *val) {
    (void)inst; (void)target; (void)param; (void)val;
}
mod_target_state_t *chain_mod_find_target_entry(chain_instance_t *inst, const char *target,
                                                const char *param) {
    (void)inst; (void)target; (void)param; return NULL;
}
void chain_mod_apply_effective_value(chain_instance_t *inst, mod_target_state_t *entry,
                                     int force_write) {
    (void)inst; (void)entry; (void)force_write;
}

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL: "); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); failures++; } } while (0)

/* Two racks and a plain page: a `child_prefix` level (pads 1..16, base 1) and
 * a `child_key_template` level (four zero-padded voices, base 0). The pad
 * level's template is repeated on a second page, as a drum module lists one
 * rack on several pages; that is one template, not two. */
static const char *RACK_JSON =
    "{\n"
    "  \"id\": \"rack\",\n"
    "  \"capabilities\": {\n"
    "    \"ui_hierarchy\": {\n"
    "      \"levels\": {\n"
    "        \"root\": { \"params\": [\n"
    "          { \"key\": \"master\", \"name\": \"Master\", \"type\": \"float\", \"min\": 0, \"max\": 1 } ] },\n"
    "        \"pads\": { \"child_prefix\": \"pad\", \"child_count\": 16, \"child_index_base\": 1,\n"
    "          \"label\": \"Pad {index}\",\n"
    "          \"params\": [\n"
    "            { \"key\": \"x\", \"name\": \"X\", \"type\": \"float\", \"min\": -2, \"max\": 2 },\n"
    "            { \"key\": \"transpose\", \"name\": \"Transpose\", \"type\": \"int\", \"min\": -48, \"max\": 48 } ] },\n"
    "        \"pads_mix\": { \"child_prefix\": \"pad\", \"child_count\": 16, \"child_index_base\": 1,\n"
    "          \"params\": [\n"
    "            { \"key\": \"pan\", \"name\": \"Pan\", \"type\": \"float\", \"min\": -1, \"max\": 1 } ] },\n"
    "        \"voices\": { \"child_key_template\": \"v{index}_{key}\", \"child_count\": 4,\n"
    "          \"child_index_digits\": 2,\n"
    "          \"params\": [\n"
    "            { \"key\": \"decay\", \"name\": \"Decay\", \"type\": \"float\", \"min\": 0.01, \"max\": 4 } ] },\n"
    "        \"empty_prefix\": { \"child_prefix\": \"\", \"child_count\": 8,\n"
    "          \"params\": [\n"
    "            { \"key\": \"tone\", \"name\": \"Tone\", \"type\": \"float\", \"min\": 0, \"max\": 1 } ] }\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "}\n";

/* The loader chain_host.c and chain_midi.c use at every module load. */
static void load_into(chain_param_info_t *params, int *count, chain_child_keys_t *ck, const char *dir)
{
    CHECK(parse_position_params(dir, params, count, ck) == 0 && *count >= 5,
          "the rack module parsed (%d params)", *count);
}

static void expect_child(chain_instance_t *inst, const char *target, const char *key,
                         const char *base, float lo, float hi)
{
    chain_param_info_t *p = find_param_by_key(inst, target, key);
    CHECK(p && !strcmp(p->key, base) && p->min_val == lo && p->max_val == hi,
          "%s %s -> %s [%g..%g] (got %s)", target, key, base, (double)lo, (double)hi,
          p ? p->key : "nothing");
}

int main(void)
{
    char dir[] = "/tmp/schwung-child-key-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char path[512];
    snprintf(path, sizeof path, "%s/module.json", dir);
    FILE *f = fopen(path, "w");
    if (!f) { perror("module.json"); return 1; }
    fputs(RACK_JSON, f);
    fclose(f);

    chain_instance_t *inst = calloc(1, sizeof(*inst));
    if (!inst) return 1;
    for (int s = 0; s < MAX_AUDIO_FX; s++) {
        inst->fx_params[s] = calloc(MAX_CHAIN_PARAMS, sizeof(chain_param_info_t));
        if (!inst->fx_params[s]) return 1;
    }

    /* ---- the synth position ---- */
    load_into(inst->synth_params, &inst->synth_param_count, &inst->synth_child_keys, dir);
    CHECK(inst->synth_child_keys.ntmpl == 2, "two racks, the repeated pad template once (got %d)",
          inst->synth_child_keys.ntmpl);

    expect_child(inst, "synth", "pad3_x", "x", -2.0f, 2.0f);
    expect_child(inst, "synth", "pad16_transpose", "transpose", -48.0f, 48.0f);
    expect_child(inst, "synth", "pad1_pan", "pan", -1.0f, 1.0f);
    expect_child(inst, "synth", "v03_decay", "decay", 0.01f, 4.0f);
    expect_child(inst, "synth", "v00_decay", "decay", 0.01f, 4.0f);
    {
        chain_param_info_t *t = find_param_by_key(inst, "synth", "pad16_transpose");
        CHECK(t && t->type == KNOB_TYPE_INT, "an instance key keeps its base's type");
    }
    /* A plain key still resolves directly. */
    expect_child(inst, "synth", "master", "master", 0.0f, 1.0f);

    /* Bounds: count, base, digits, an undeclared base key, a non-digit index,
     * and an EMPTY prefix, which is not a rack. */
    CHECK(!find_param_by_key(inst, "synth", "pad17_x"), "pad 17 is past child_count");
    CHECK(!find_param_by_key(inst, "synth", "pad0_x"), "pad 0 is below child_index_base");
    CHECK(!find_param_by_key(inst, "synth", "v04_decay"), "voice 4 is past child_count");
    CHECK(!find_param_by_key(inst, "synth", "v3_decay"), "child_index_digits requires the padding");
    CHECK(!find_param_by_key(inst, "synth", "pad3_nonsense"), "an undeclared base key stays unknown");
    CHECK(!find_param_by_key(inst, "synth", "padx_x"), "the index is digits");
    CHECK(!find_param_by_key(inst, "synth", "3_tone"), "an empty child_prefix claims nothing");

    /* The alias cache: a second lookup answers the same entry, and a table
     * replaced underneath (a module reload, the runtime chain_params refresh)
     * re-resolves instead of answering with whatever sits at the old index. */
    {
        chain_param_info_t *x = find_param_by_key(inst, "synth", "pad3_x");
        CHECK(x && find_param_by_key(inst, "synth", "pad3_x") == x, "second lookup: same entry");
        if (x) {
            chain_param_info_t saved = *x;
            snprintf(x->key, sizeof x->key, "not_x");
            CHECK(find_param_by_key(inst, "synth", "pad3_x") == NULL,
                  "a stale alias answered with another parameter");
            *x = saved;
            CHECK(find_param_by_key(inst, "synth", "pad3_x") == x, "and re-resolves once it is back");
        }
    }
    /* Past the cache's size it evicts round-robin and is still right. */
    for (int round = 0; round < 3; round++) {
        for (int pad = 1; pad <= 16; pad++) {
            char k[32];
            snprintf(k, sizeof k, "pad%d_%s", pad, round == 1 ? "pan" : "x");
            chain_param_info_t *p = find_param_by_key(inst, "synth", k);
            if (!p || strcmp(p->key, round == 1 ? "pan" : "x")) {
                CHECK(0, "%s did not resolve past the cache size", k);
                break;
            }
        }
    }

    /* A module with no rack: no templates, and loading NULL (an unload)
     * clears them. */
    chain_child_keys_load(&inst->synth_child_keys, NULL);
    CHECK(inst->synth_child_keys.ntmpl == 0 && inst->synth_child_keys.nalias == 0,
          "an unload clears the templates and the cache");
    CHECK(!find_param_by_key(inst, "synth", "pad3_x"), "after an unload nothing resolves");

    /* A module whose params cannot be parsed leaves no templates behind, even
     * when its rack itself is readable: the same module.json grown past the
     * parameter parser's size limit (the template reader allows more). */
    char big_dir[] = "/tmp/schwung-child-key-big-XXXXXX";
    char big_path[512];
    if (!mkdtemp(big_dir)) { perror("mkdtemp"); return 1; }
    snprintf(big_path, sizeof big_path, "%s/module.json", big_dir);
    {
        FILE *bf = fopen(big_path, "w");
        if (!bf) { perror("big module.json"); return 1; }
        fputs("{ \"description\": \"", bf);
        for (int i = 0; i < 70000; i++) fputc('x', bf);
        fputs("\",", bf);
        fputs(strchr(RACK_JSON, '{') + 1, bf);
        fclose(bf);
        int n = 0;
        chain_child_tmpl_t probe[CHAIN_CHILD_TMPL_MAX];
        CHECK(parse_child_templates(big_dir, probe, CHAIN_CHILD_TMPL_MAX) == 2,
              "control: the oversized module's racks are readable");
        load_into(inst->synth_params, &inst->synth_param_count, &inst->synth_child_keys, dir);
        CHECK(parse_position_params(big_dir, inst->synth_params, &n, &inst->synth_child_keys) < 0 &&
              inst->synth_child_keys.ntmpl == 0, "a failed load keeps no rack");
        inst->synth_param_count = 0;
    }

    /* ---- every audio FX position, fx3 and fx4 included ---- */
    for (int s = 0; s < MAX_AUDIO_FX; s++) {
        load_into(inst->fx_params[s], &inst->fx_param_counts[s], &inst->fx_child_keys[s], dir);
        char target[8];
        snprintf(target, sizeof target, "fx%d", s + 1);
        expect_child(inst, target, "pad5_x", "x", -2.0f, 2.0f);
        expect_child(inst, target, "v01_decay", "decay", 0.01f, 4.0f);
    }
    /* Positions are independent: an empty fx4 resolves nothing. */
    inst->fx_param_counts[3] = 0;
    chain_child_keys_load(&inst->fx_child_keys[3], NULL);
    CHECK(!find_param_by_key(inst, "fx4", "pad5_x"), "an emptied fx4 keeps no rack");
    expect_child(inst, "fx3", "pad5_x", "x", -2.0f, 2.0f);

    /* ---- both MIDI FX positions ---- */
    for (int s = 0; s < MAX_MIDI_FX; s++) {
        load_into(inst->midi_fx_params[s], &inst->midi_fx_param_counts[s],
                  &inst->midi_fx_child_keys[s], dir);
        char target[12];
        snprintf(target, sizeof target, "midi_fx%d", s + 1);
        expect_child(inst, target, "pad2_transpose", "transpose", -48.0f, 48.0f);
    }

    /* ---- the matcher alone, on template shapes the fixture does not use ---- */
    {
        char base[48];
        chain_child_tmpl_t alt[2] = { { "{key}_v{index}", 0, 4, 0 }, { "p{index}{key}", 0, 16, 2 } };
        CHECK(chain_child_key_base(alt, 2, "cutoff_v3", base, sizeof base) && !strcmp(base, "cutoff"),
              "key-first templates");
        CHECK(!chain_child_key_base(alt, 2, "cutoff_v4", base, sizeof base), "count bounds it");
        CHECK(chain_child_key_base(alt, 2, "p07decay", base, sizeof base) && !strcmp(base, "decay"),
              "zero-padded, no separator");
        CHECK(!chain_child_key_base(alt, 2, "p7decay", base, sizeof base),
              "digits must be padded when declared");
        /* A template with no {index} (a focus-follow level) names no instance. */
        chain_child_tmpl_t focus[1] = { { "{key}", 1, 16, 0 } };
        CHECK(!chain_child_key_base(focus, 1, "cutoff", base, sizeof base),
              "a template without {index} is not an instance key");
    }

    unlink(path);
    rmdir(dir);
    unlink(big_path);
    rmdir(big_dir);
    for (int s = 0; s < MAX_AUDIO_FX; s++) free(inst->fx_params[s]);
    free(inst);

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("PASS: a rack's instance keys resolve to their template's metadata\n");
    return 0;
}
