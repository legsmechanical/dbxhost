/* Asks from the browser editor, and what the device UI answers.
 *
 * Part of the seq8.c single translation unit (#included at FILE scope before
 * seq8_set_param.c), NOT a standalone TU.
 *
 * Some edits belong to the device UI, not to this engine: a track's
 * instrument, type and effects, and every song edit (its queue, its refusals
 * and its Undo live there). The browser writes such a request here as
 *
 *     ui_ask "<seq> <verb> <args>"
 *
 * It waits in a small ring. The device UI sees the count move (the last field
 * of state_snapshot), reads each one (ui_ask_<i>), runs its own function and
 * writes the outcome back, which the browser finds in its snapshot:
 *
 *     ui_ans  "<seq> <code> <text>"   rui_ans
 *     ui_busy "<text>"                rui_busy   the progress card, if any
 *     ui_cat  "<text>"                rui_cat    what the pickers list
 *
 * Nothing here is saved, and nothing here touches a clip: a change bumps only
 * the browser-facing rev (rui_content), never the device's resync.
 *
 * RT: copies into the instance's own buffers; no allocation, no I/O. The
 * snapshot may be serialized on a worker thread while a text is written, so
 * each text has two copies and the index moves once the new one is whole. */

/* Copy `val`, keeping out what would break the snapshot's JSON. */
static void rtext_set(char *buf, int cap, uint8_t *which, const char *val) {
    const int to = __atomic_load_n(which, __ATOMIC_RELAXED) ? 0 : 1;
    char *d = buf + to * cap;
    int n = 0;
    for (const char *p = val ? val : ""; *p && n < cap - 1; p++) {
        unsigned char ch = (unsigned char)*p;
        d[n++] = (ch < 0x20 || ch == '"' || ch == '\\' || ch == 0x7f) ? ' ' : (char)ch;
    }
    /* never end inside a UTF-8 character */
    if (n == cap - 1) {
        while (n > 0 && ((unsigned char)d[n - 1] & 0xC0) == 0x80) n--;
        if (n > 0 && (unsigned char)d[n - 1] >= 0xC0) n--;
    }
    d[n] = '\0';
    __atomic_store_n(which, (uint8_t)to, __ATOMIC_RELEASE);
}
static const char *rtext_get(const char *buf, int cap, const uint8_t *which) {
    return buf + (__atomic_load_n(which, __ATOMIC_ACQUIRE) ? cap : 0);
}

/* ui_* keys. Consumes the whole prefix. */
static int remote_set_param(seq8_instance_t *inst, const char *key, const char *val) {
    if (!strcmp(key, "ui_ask")) {
        char *d = inst->rask[inst->rask_n % RASK_RING];
        int n = 0;
        for (; val[n] && n < RASK_LEN - 1; n++) d[n] = val[n];
        if (val[n]) return 1;                 /* longer than an ask can be: not taken, so never run cut short */
        d[n] = '\0';
        if (!n) return 1;
        inst->rask_n++;
        return 1;
    }
    if (!strcmp(key, "ui_ans"))
        rtext_set(&inst->rans[0][0], RANS_LEN, &inst->rans_at, val);
    else if (!strcmp(key, "ui_busy"))
        rtext_set(&inst->rbusy[0][0], RANS_LEN, &inst->rbusy_at, val);
    else if (!strcmp(key, "ui_cat"))
        rtext_set(&inst->rcat[0][0], RCAT_LEN, &inst->rcat_at, val);
    else return 1;
    rui_content(inst);
    return 1;
}

/* "ui_ask_<i>": ask number i (counted from 0), "" once its place was taken by
 * a newer one. -2 for a key that is not this file's. */
static int remote_get_param(const seq8_instance_t *inst, const char *key, char *out, int out_len) {
    if (strncmp(key, "ui_ask_", 7)) return -2;
    const uint32_t i = (uint32_t)strtoul(key + 7, NULL, 10);
    const uint32_t have = inst->rask_n;
    const int gone = i >= have || have - i > RASK_RING;
    return snprintf(out, (size_t)out_len, "%s", gone ? "" : inst->rask[i % RASK_RING]);
}

/* The snapshot's fields for the above, and the song's (song_remote_snapshot).
 * Always all of them: the browser keeps the last value of a key it is not
 * sent. Every field is bounded, and comes before the note lists, which are
 * what gives way when a snapshot is full. */
static int remote_snapshot(seq8_instance_t *inst, char *out, int n, int out_len) {
    #define RAPP(...) do { if (n < out_len) n += snprintf(out + n, (size_t)(out_len - n), __VA_ARGS__); } while (0)
    RAPP(",\"rui_ans\":\"%s\"", rtext_get(&inst->rans[0][0], RANS_LEN, &inst->rans_at));
    RAPP(",\"rui_busy\":\"%s\"", rtext_get(&inst->rbusy[0][0], RANS_LEN, &inst->rbusy_at));
    RAPP(",\"rui_cat\":\"%s\"", rtext_get(&inst->rcat[0][0], RCAT_LEN, &inst->rcat_at));
    RAPP(",\"rui_nat\":\"%d\"", inst->native_mode ? 1 : 0);   /* no Move: the page offers none */
    #undef RAPP
    return song_remote_snapshot(inst, out, n, out_len);
}
