/*
 * What the chain's parameter table holds for a module with a ui_hierarchy.
 *
 * Two Schwung 1.10 behaviours (upstream chain_params.c, #553):
 *
 *   1. A key declared on several levels keeps its FIRST declaration. A drum
 *      module lists its pad selector and link switch on each pad page because
 *      each page shows them; that used to be a fatal "duplicate" which threw
 *      the whole hierarchy away, so the table fell back to chain_params and not
 *      one pad parameter was typed.
 *   2. chain_params is MERGED into a hierarchy that declares params inline: a
 *      module may declare its rack in the hierarchy and its globals only in
 *      chain_params. A key both declare keeps the hierarchy's. Only the types
 *      C models are taken (a filepath is not a knob), through the brace-aware
 *      parser, so an entry with nested objects is not cut at its first '}'.
 *
 * The table is what the chain serves as `<comp>:chain_params` when a module
 * does not answer that itself, and what typing, modulation ranges and value
 * formatting read. Runs the real chain_params.c; the first block is upstream's
 * own test against DR32's real module.json (tests/fixtures/dr32).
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

static int write_module(char *dir, const char *json)
{
    if (!mkdtemp(dir)) { perror("mkdtemp"); return -1; }
    char path[512];
    snprintf(path, sizeof path, "%s/module.json", dir);
    FILE *f = fopen(path, "w");
    if (!f) { perror("module.json"); return -1; }
    fputs(json, f);
    fclose(f);
    return 0;
}

static void remove_module(const char *dir)
{
    char path[512];
    snprintf(path, sizeof path, "%s/module.json", dir);
    unlink(path);
    rmdir(dir);
}

/* A key on two levels, with DIFFERENT metadata, so "first" is observable. */
static const char *DUP_JSON =
    "{ \"capabilities\": {\n"
    "  \"ui_hierarchy\": { \"levels\": {\n"
    "    \"a\": { \"params\": [\n"
    "      { \"key\": \"sel\", \"name\": \"Sel\", \"type\": \"int\", \"min\": 1, \"max\": 8 },\n"
    "      { \"key\": \"cut\", \"name\": \"Cut\", \"type\": \"float\", \"min\": 0, \"max\": 1 } ] },\n"
    "    \"b\": { \"params\": [\n"
    "      { \"key\": \"sel\", \"name\": \"Sel B\", \"type\": \"int\", \"min\": 0, \"max\": 99 },\n"
    "      { \"key\": \"res\", \"name\": \"Res\", \"type\": \"float\", \"min\": 0, \"max\": 4 } ] }\n"
    "  } },\n"
    "  \"chain_params\": [\n"
    "    { \"key\": \"legacy_only\", \"name\": \"Legacy\", \"type\": \"float\", \"min\": 0, \"max\": 1 } ]\n"
    "} }\n";

/* Inline hierarchy params plus globals only in chain_params: one shared key
 * with different metadata, a filepath, a string, and an entry whose nested
 * object would end a flat scan early. */
static const char *MERGE_JSON =
    "{ \"capabilities\": {\n"
    "  \"ui_hierarchy\": { \"levels\": {\n"
    "    \"root\": { \"params\": [\n"
    "      { \"key\": \"cutoff\", \"name\": \"Cutoff\", \"type\": \"float\", \"min\": 20, \"max\": 20000 },\n"
    "      { \"key\": \"shared\", \"name\": \"Shared H\", \"type\": \"int\", \"min\": 0, \"max\": 7 } ] }\n"
    "  } },\n"
    "  \"chain_params\": [\n"
    "    { \"key\": \"shared\", \"name\": \"Shared C\", \"type\": \"float\", \"min\": -1, \"max\": 1 },\n"
    "    { \"key\": \"sample\", \"name\": \"Sample\", \"type\": \"filepath\", \"root\": \"/x\",\n"
    "      \"browser_hooks\": { \"on_open\": { \"key\": \"phantom\", \"type\": \"float\" } } },\n"
    "    { \"key\": \"label\", \"name\": \"Label\", \"type\": \"string\" },\n"
    "    { \"key\": \"mode\", \"name\": \"Mode\", \"type\": \"enum\", \"options\": [\"A\", \"B\", \"C\"],\n"
    "      \"meta\": { \"hint\": { \"x\": 1 } }, \"default\": \"B\" },\n"
    "    { \"key\": \"wide\", \"name\": \"Wide\", \"type\": \"integer\", \"min\": 0, \"max\": 9 },\n"
    "    { \"key\": \"shape\", \"name\": \"Shape {\", \"type\": \"enum\", \"options\": [\"(\", \"{\"] },\n"
    "    { \"key\": \"master\", \"name\": \"Master\", \"type\": \"float\", \"min\": -60, \"max\": 6 }\n"
    "  ]\n"
    "} }\n";

int main(void)
{
    chain_instance_t *dr = calloc(1, sizeof(*dr));
    if (!dr) return 1;

    /* ===== upstream's case: DR32's real module.json ===== */
    CHECK(parse_chain_params("tests/fixtures/dr32", dr->synth_params, &dr->synth_param_count) == 0 &&
          dr->synth_param_count > 20,
          "dr32's hierarchy parsed (%d params) -- a key on several levels is not fatal",
          dr->synth_param_count);
    CHECK(find_param_info(dr->synth_params, dr->synth_param_count, "master") != NULL,
          "dr32's master is typed");
    /* chain_params' `kit` is a FILEPATH carrying nested browser hooks: not a
     * knob, and its hooks are not parameters. The flat legacy parser used to
     * turn it into a float plus two phantoms. */
    CHECK(!find_param_info(dr->synth_params, dr->synth_param_count, "kit") &&
          !find_param_info(dr->synth_params, dr->synth_param_count, "kit_restore") &&
          !find_param_info(dr->synth_params, dr->synth_param_count, "kit_mark"),
          "no filepath knob and no phantom hook params from the merge");
    chain_child_keys_load(&dr->synth_child_keys, "tests/fixtures/dr32");
    const chain_child_keys_t *ck = &dr->synth_child_keys;
    CHECK(ck->ntmpl == 1 && !strcmp(ck->tmpl[0].tmpl, "pad{index}_{key}") &&
          ck->tmpl[0].base == 1 && ck->tmpl[0].count == 32,
          "one template, pads 1..32 (got %d: %s base %d count %d)", ck->ntmpl,
          ck->tmpl[0].tmpl, ck->tmpl[0].base, ck->tmpl[0].count);
    chain_param_info_t *t7 = find_param_by_key(dr, "synth", "pad7_transpose");
    CHECK(t7 && !strcmp(t7->key, "transpose") && t7->type == KNOB_TYPE_INT &&
          t7->min_val == -48.0f && t7->max_val == 48.0f,
          "pad7_transpose has transpose's metadata");
    chain_param_info_t *v32 = find_param_by_key(dr, "synth", "pad32_volume");
    CHECK(v32 && !strcmp(v32->key, "volume") && v32->min_val == -36.0f, "pad32_volume (a Mix-page key)");
    CHECK(!find_param_by_key(dr, "synth", "pad33_transpose"), "pad 33 is not an instance");

    /* The same module in the fork's fourth FX position reads the same table. */
    dr->fx_params[3] = calloc(MAX_CHAIN_PARAMS, sizeof(chain_param_info_t));
    if (!dr->fx_params[3]) return 1;
    CHECK(parse_position_params("tests/fixtures/dr32", dr->fx_params[3], &dr->fx_param_counts[3],
                                &dr->fx_child_keys[3]) == 0 &&
          dr->fx_param_counts[3] == dr->synth_param_count, "fx4 reads the same table (%d vs %d)",
          dr->fx_param_counts[3], dr->synth_param_count);
    chain_param_info_t *f7 = find_param_by_key(dr, "fx4", "pad7_transpose");
    CHECK(f7 && !strcmp(f7->key, "transpose"), "fx4 pad7_transpose is typed");

    /* ===== a key on two levels keeps its FIRST declaration ===== */
    {
        char dir[] = "/tmp/schwung-cp-dup-XXXXXX";
        if (write_module(dir, DUP_JSON) != 0) return 1;
        chain_param_info_t p[MAX_CHAIN_PARAMS];
        int n = -1;
        CHECK(parse_chain_params(dir, p, &n) == 0, "the module parsed");
        chain_param_info_t *sel = find_param_info(p, n, "sel");
        CHECK(sel && sel->min_val == 1.0f && sel->max_val == 8.0f && !strcmp(sel->name, "Sel"),
              "sel keeps level a's declaration (got %s)", sel ? sel->name : "nothing");
        int sels = 0;
        for (int i = 0; i < n; i++) sels += !strcmp(p[i].key, "sel");
        CHECK(sels == 1, "sel appears once (%d)", sels);
        CHECK(find_param_info(p, n, "cut") && find_param_info(p, n, "res"),
              "every other level's params are kept");
        /* The hierarchy survived, so the table is not the chain_params fallback:
         * the merge appends the chain_params-only key after it. */
        CHECK(n == 4 && !strcmp(p[0].key, "sel") && !strcmp(p[3].key, "legacy_only"),
              "hierarchy first, then the merged chain_params key (n=%d, first %s)", n,
              n > 0 ? p[0].key : "-");
        remove_module(dir);
    }

    /* ===== chain_params merged into an inline hierarchy ===== */
    {
        char dir[] = "/tmp/schwung-cp-merge-XXXXXX";
        if (write_module(dir, MERGE_JSON) != 0) return 1;
        chain_param_info_t p[MAX_CHAIN_PARAMS];
        int n = -1;
        CHECK(parse_chain_params(dir, p, &n) == 0, "the module parsed");
        chain_param_info_t *m = find_param_info(p, n, "master");
        CHECK(m && m->type == KNOB_TYPE_FLOAT && m->min_val == -60.0f && m->max_val == 6.0f,
              "a global only in chain_params is merged in");
        chain_param_info_t *mode = find_param_info(p, n, "mode");
        CHECK(mode && mode->type == KNOB_TYPE_ENUM && mode->option_count == 3,
              "an enum with a nested object is parsed whole (%d options)",
              mode ? mode->option_count : -1);
        chain_param_info_t *sh = find_param_info(p, n, "shared");
        CHECK(sh && sh->type == KNOB_TYPE_INT && sh->max_val == 7.0f && !strcmp(sh->name, "Shared H"),
              "a key both declare keeps the hierarchy's");
        CHECK(find_param_info(p, n, "cutoff") != NULL, "the hierarchy's own params stay");
        CHECK(!find_param_info(p, n, "sample") && !find_param_info(p, n, "label") &&
              !find_param_info(p, n, "phantom"),
              "no filepath or string knob, and no phantom from a nested object");
        /* Only the exact type names the chain models: "integer" is not "int",
         * though the param parser would read it as one by its prefix. */
        CHECK(!find_param_info(p, n, "wide"), "a type the chain does not model is not merged");
        /* A brace inside a string is text: the walk must not count it, or
         * the object never closes and every entry after it is lost. */
        chain_param_info_t *shape = find_param_info(p, n, "shape");
        CHECK(shape && shape->type == KNOB_TYPE_ENUM && shape->option_count == 2,
              "an entry with a brace in its strings is parsed (%d options)",
              shape ? shape->option_count : -1);
        CHECK(n == 5, "cutoff, shared, mode, shape, master (n=%d)", n);
        remove_module(dir);
    }

    for (int s = 0; s < MAX_AUDIO_FX; s++) free(dr->fx_params[s]);
    free(dr);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("PASS: a hierarchy keeps a repeated key's first declaration and merges chain_params\n");
    return 0;
}
