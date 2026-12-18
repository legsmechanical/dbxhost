/*
 * module_path_guard.h — may this path be dlopen()ed as module code?
 *
 * The Master FX, send FX and Move FX loaders take a FULL path to a module's
 * .so as their value ("master_fx:fx1:module" = "/…/modules/audio_fx/x/x.so"),
 * and that value can arrive from outside the process: the param mailbox and
 * lane are fed by the on-device UI, and also by the web manager on behalf of a
 * browser. A loader that dlopen()s whatever it is handed runs any library on
 * the disk — one a browser just uploaded, for instance — inside the audio
 * process. So every such loader asks this first.
 *
 * The rule: the path, with every symlink and ".." resolved, must name a file
 * INSIDE one of the module trees. Two trees, because a fork's install keeps
 * its own modules/ and may share the stock one (an audio_fx directory that is
 * a symlink into the stock tree resolves there, and that is legitimate):
 *
 *   SCHWUNG_INSTALL_DIR "/modules"   this build's own tree
 *   SCHWUNG_STOCK_DIR   "/modules"   the stock tree (the same one in a stock build)
 *
 * Both roots are resolved too, so a tree that is itself reached through a
 * symlink still matches. A root that does not exist matches nothing. A path
 * that does not exist is refused — dlopen() would fail on it anyway.
 *
 * Empty means "unload" to every caller and is NOT this header's business: the
 * callers handle it before they get here.
 *
 * Not for the SPI-callback hot path in general — realpath() stats each path
 * component — but every caller is a loader that is about to dlopen(), which
 * costs far more. Unit-tested by tests/host/test_module_path_guard.c.
 */
#ifndef SCHWUNG_MODULE_PATH_GUARD_H
#define SCHWUNG_MODULE_PATH_GUARD_H

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "schwung_paths.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* 1 if `path` resolves to something strictly inside one of `roots`. */
static inline int module_path_within(const char *path,
                                     const char *const *roots, int n_roots)
{
    char real[PATH_MAX];
    if (!path || !path[0]) return 0;
    if (!realpath(path, real)) return 0;
    for (int i = 0; i < n_roots; i++) {
        char root[PATH_MAX];
        if (!roots[i] || !realpath(roots[i], root)) continue;
        size_t n = strlen(root);
        /* "/x/modules/…" — the separator after the root is required, so a
         * sibling such as "/x/modules-evil/…" does not pass as a prefix. */
        if (n > 0 && strncmp(real, root, n) == 0 && real[n] == '/') return 1;
    }
    return 0;
}

/* 1 if `path` may be dlopen()ed as a module by this build. */
static inline int module_path_allowed(const char *path)
{
    static const char *const roots[] = {
        SCHWUNG_INSTALL_DIR "/modules",
        SCHWUNG_STOCK_DIR "/modules",
    };
    return module_path_within(path, roots, (int)(sizeof(roots) / sizeof(roots[0])));
}

#endif /* SCHWUNG_MODULE_PATH_GUARD_H */
