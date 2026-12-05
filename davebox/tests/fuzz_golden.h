/* tests/fuzz_golden.h — a fuzzer's plays pinned seed by seed. The fuzzers
 * compare a song with itself after an edit (combined, say), so a change to
 * how every song plays keeps them green. This hashes what each seed's plays
 * produced (events or audio, in order) and holds the hashes to
 * tests/goldens/song/fuzz/<unit>.txt, made on the code before the Song mode
 * refactor:
 *   fzg_seed(seed)          — the seed's plays start (call it first in the loop)
 *   fzg_add(p, n)           — n bytes of what it played
 * At exit every seed run is checked against its line (a run of fewer seeds
 * checks those); a seed with no line, or another hash, fails the unit.
 * UPDATE_GOLDENS=1 writes the seeds run into the file (the others kept).
 * The first line names the platform it was made on (an echo is timed in
 * samples, so floats reach a tick): elsewhere the check is skipped, said so.
 * A unit that never calls fzg_seed checks nothing. */
#ifndef FUZZ_GOLDEN_H
#define FUZZ_GOLDEN_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>

#define FZG_SEEDS 4096
static uint64_t fzg_h[FZG_SEEDS];
static uint8_t fzg_ran[FZG_SEEDS];
static int fzg_cur = -1, fzg_hooked;

static const char *fzg_platform(void) {
#if defined(__APPLE__) && defined(__aarch64__)
    return "darwin-arm64";
#elif defined(__APPLE__)
    return "darwin-x86_64";
#elif defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x86_64";
#endif
}
static void fzg_unit(char *out, size_t n) {
    const char *b = strrchr(__BASE_FILE__, '/');
    b = b ? b + 1 : __BASE_FILE__;
    snprintf(out, n, "%s", b);
    char *dot = strrchr(out, '.');
    if (dot) *dot = 0;
}
static void fzg_finish(void) {
    char unit[128], path[256], line[128];
    static uint64_t want[FZG_SEEDS];
    static uint8_t have[FZG_SEEDS];
    int ran = 0, bad = 0, missing = 0, plat_ok = 1;
    fzg_unit(unit, sizeof unit);
    snprintf(path, sizeof path, "tests/goldens/song/fuzz/%s.txt", unit);
    memset(have, 0, sizeof have);
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\n")] = 0;
            plat_ok = !strcmp(line, fzg_platform());
        }
        int s; unsigned long long v;
        while (fgets(line, sizeof line, f))
            if (sscanf(line, "%d %llx", &s, &v) == 2 && s >= 0 && s < FZG_SEEDS) { want[s] = v; have[s] = 1; }
        fclose(f);
    }
    for (int s = 0; s < FZG_SEEDS; s++) ran += fzg_ran[s];
    if (getenv("UPDATE_GOLDENS")) {
        mkdir("tests/goldens/song", 0775);
        mkdir("tests/goldens/song/fuzz", 0775);
        FILE *g = fopen(path, "w");
        if (!g) { printf("FAIL: cannot write %s\n", path); fflush(stdout); _exit(1); }
        fprintf(g, "%s\n", fzg_platform());
        for (int s = 0; s < FZG_SEEDS; s++) {
            if (fzg_ran[s]) fprintf(g, "%d %016llx\n", s, (unsigned long long)fzg_h[s]);
            else if (have[s] && plat_ok) fprintf(g, "%d %016llx\n", s, (unsigned long long)want[s]);
        }
        fclose(g);
        fprintf(stderr, "  [updated %s: %d seeds]\n", path, ran);
        return;
    }
    if (!f) { printf("FAIL: %s is missing (UPDATE_GOLDENS=1 makes it)\n", path); fflush(stdout); _exit(1); }
    if (!plat_ok) { printf("  skip — fuzz golden %s: pinned on another platform than %s\n", unit, fzg_platform()); return; }
    for (int s = 0; s < FZG_SEEDS; s++) {
        if (!fzg_ran[s]) continue;
        if (!have[s]) { missing++; continue; }
        if (want[s] != fzg_h[s]) {
            if (bad < 8) printf("  seed %d plays other than its golden (%016llx, golden %016llx)\n", s,
                                (unsigned long long)fzg_h[s], (unsigned long long)want[s]);
            bad++;
        }
    }
    if (bad || missing) {
        printf("FAIL: fuzz golden %s: %d of %d seeds play other than before, %d have no golden\n", unit, bad, ran, missing);
        fflush(stdout);
        _exit(1);
    }
    printf("  fuzz golden %s: %d seeds play as before\n", unit, ran);
}
static void fzg_seed(int seed) {
    if (!fzg_hooked) { fzg_hooked = 1; atexit(fzg_finish); }
    fzg_cur = seed >= 0 && seed < FZG_SEEDS ? seed : -1;
    if (fzg_cur >= 0) { fzg_h[fzg_cur] = 1469598103934665603ull; fzg_ran[fzg_cur] = 1; }
}
static void fzg_add(const void *p, size_t n) {
    if (fzg_cur < 0) return;
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = fzg_h[fzg_cur];
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    fzg_h[fzg_cur] = h;
}
static void fzg_u32(uint32_t v) { fzg_add(&v, sizeof v); }
#endif
