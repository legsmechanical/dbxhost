/* test_module_path_guard — module_path_within(): which paths a module loader
 * may dlopen().
 *
 * Run against a real directory tree with real symlinks and the real
 * realpath(): the whole value of the check is what the kernel resolves, and a
 * stub would only re-assert what the check already believes.
 *
 * Each refusal has a near-miss control that must pass, so a check that refused
 * everything would fail here too. */
#define _DEFAULT_SOURCE    /* glibc: mkdtemp/symlink/realpath under -std=c11 */
#define _DARWIN_C_SOURCE   /* macOS: the same job (see test_project_path.c) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "module_path_guard.h"

static int failures = 0;
static char T[PATH_MAX];

static void expect(const char *what, int got, int want) {
    if (got != want) {
        fprintf(stderr, "FAIL: %s: got %d, want %d\n", what, got, want);
        failures++;
    }
}

static const char *at(const char *rel) {
    static char buf[4][PATH_MAX];
    static int i = 0;
    i = (i + 1) % 4;
    snprintf(buf[i], sizeof(buf[i]), "%s/%s", T, rel);
    return buf[i];
}

static void mk(const char *rel) {
    if (mkdir(at(rel), 0755) != 0) { perror(at(rel)); exit(2); }
}

static void touch(const char *rel) {
    FILE *f = fopen(at(rel), "w");
    if (!f) { perror(at(rel)); exit(2); }
    fclose(f);
}

static void link_to(const char *target_rel, const char *link_rel) {
    char target[PATH_MAX];
    snprintf(target, sizeof(target), "%s", at(target_rel));
    if (symlink(target, at(link_rel)) != 0) { perror(at(link_rel)); exit(2); }
}

int main(void) {
    snprintf(T, sizeof(T), "%s/modpath.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(T)) { perror("mkdtemp"); return 2; }

    /* install/modules  — this build's tree
     * stock/modules    — the stock tree
     * install/modules/audio_fx -> stock/modules/audio_fx (as the fork ships) */
    mk("install"); mk("install/modules"); mk("install/modules/tools");
    mk("install/modules/tools/t"); touch("install/modules/tools/t/dsp.so");
    mk("stock"); mk("stock/modules"); mk("stock/modules/audio_fx");
    mk("stock/modules/audio_fx/fx"); touch("stock/modules/audio_fx/fx/fx.so");
    link_to("stock/modules/audio_fx", "install/modules/audio_fx");
    /* outside both trees */
    touch("evil.so");
    mk("install/modules-evil"); touch("install/modules-evil/x.so");
    mk("outside"); touch("outside/fx.so");
    link_to("outside", "stock/modules/audio_fx/escape");
    /* a root reached through a symlink */
    link_to("install/modules", "rootlink");

    const char *roots[] = { at("install/modules"), at("stock/modules") };
    char r0[PATH_MAX], r1[PATH_MAX];
    snprintf(r0, sizeof(r0), "%s", roots[0]);
    snprintf(r1, sizeof(r1), "%s", roots[1]);
    const char *const R[] = { r0, r1 };

    /* inside: each tree, and the stock tree through the fork's symlink */
    expect("own tree", module_path_within(at("install/modules/tools/t/dsp.so"), R, 2), 1);
    expect("stock tree", module_path_within(at("stock/modules/audio_fx/fx/fx.so"), R, 2), 1);
    expect("stock tree through the audio_fx symlink",
           module_path_within(at("install/modules/audio_fx/fx/fx.so"), R, 2), 1);

    /* outside */
    expect("a file outside both trees", module_path_within(at("evil.so"), R, 2), 0);
    expect("'..' out of the tree",
           module_path_within(at("install/modules/tools/../../../evil.so"), R, 2), 0);
    expect("'..' that stays inside (control)",
           module_path_within(at("install/modules/tools/../tools/t/dsp.so"), R, 2), 1);
    expect("a sibling sharing the root as a prefix",
           module_path_within(at("install/modules-evil/x.so"), R, 2), 0);
    expect("a symlink inside a tree that points out of it",
           module_path_within(at("stock/modules/audio_fx/escape/fx.so"), R, 2), 0);
    expect("the root itself is not a module",
           module_path_within(at("install/modules"), R, 2), 0);
    expect("a path that does not exist",
           module_path_within(at("install/modules/tools/t/none.so"), R, 2), 0);
    expect("empty", module_path_within("", R, 2), 0);
    expect("NULL", module_path_within(NULL, R, 2), 0);

    /* roots: a root through a symlink still matches; a missing root matches
     * nothing and does not stop the next one from matching */
    {
        char rl[PATH_MAX];
        snprintf(rl, sizeof(rl), "%s", at("rootlink"));
        const char *const L[] = { rl };
        expect("a root reached through a symlink",
               module_path_within(at("install/modules/tools/t/dsp.so"), L, 1), 1);
        char gone[PATH_MAX];
        snprintf(gone, sizeof(gone), "%s", at("no-such-root"));
        const char *const G[] = { gone, r1 };
        expect("a missing root is skipped",
               module_path_within(at("stock/modules/audio_fx/fx/fx.so"), G, 2), 1);
        expect("a missing root matches nothing",
               module_path_within(at("evil.so"), G, 1), 0);
    }

    /* the build's own roots never admit a scratch file */
    expect("module_path_allowed refuses a temp file", module_path_allowed(at("evil.so")), 0);

    /* The compiled-in list. The Makefile points both roots into the build
     * directory, so real trees can stand there: each must be admitted on its
     * own — a fork that dropped the stock tree would refuse every Master FX. */
    {
        char cmd[3 * PATH_MAX];
        snprintf(cmd, sizeof(cmd),
                 "rm -rf '%s' '%s' && mkdir -p '%s/fx' '%s/fx' && touch '%s/fx/a.so' '%s/fx/b.so' '%s/fx-outside.so'",
                 SCHWUNG_INSTALL_DIR, SCHWUNG_STOCK_DIR, SCHWUNG_INSTALL_DIR "/modules",
                 SCHWUNG_STOCK_DIR "/modules", SCHWUNG_INSTALL_DIR "/modules",
                 SCHWUNG_STOCK_DIR "/modules", SCHWUNG_STOCK_DIR);
        if (system(cmd) != 0) { fprintf(stderr, "FAIL: could not build the root trees\n"); return 1; }
        expect("this build's own tree", module_path_allowed(SCHWUNG_INSTALL_DIR "/modules/fx/a.so"), 1);
        expect("the stock tree", module_path_allowed(SCHWUNG_STOCK_DIR "/modules/fx/b.so"), 1);
        expect("beside a tree, not in it",
               module_path_allowed(SCHWUNG_STOCK_DIR "/modules/../fx-outside.so"), 0);
    }

    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", T);
    if (system(cmd) != 0) fprintf(stderr, "warning: could not remove %s\n", T);

    if (failures) {
        fprintf(stderr, "FAIL: %d module path check(s) failed\n", failures);
        return 1;
    }
    printf("PASS: module loaders dlopen only inside the module trees\n");
    return 0;
}
