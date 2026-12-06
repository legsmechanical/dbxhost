/* tests/js/test_song_entry_read.mjs — entering the song reads it in ONE round
 * trip (the host's bulk read; each single read is a blocking ~2.9 ms on the
 * device): the press that enters makes no single read of a song key and one
 * bulk read, and the song is on the screen at once, regions and all. A bulk
 * answer that comes back short falls back to single reads, and the song still
 * shows. */
import { rig, bootSong, step, assert, finish, SHIFT, NOTE_SESSION } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick } = r;
const dsp = rig.dsp;
dsp.song_sr = '2|1:0:32:0:7:0.0.0.-1.-1.-1.-1.-1:0;2:64:32:0:3:1.1.-1.-1.-1.-1.-1.-1:0;';
dsp.song_cs = new Array(128).fill(16).join(' ');
dsp.song_ms = '0 0 0 0 0 0'; dsp.song_pa = '0|'; dsp.song_comps = '0 0|'; dsp.song_pos = '0 0 0';
dsp.song_digest = [5, 96, 0, 0, 0, 0, 0, 0, 1, 0].join(' ') + '|';

/* every read, split into the single ones and the bulk ones (the stub answers
 * a bulk read through the single read: those are the bulk's, not singles) */
/* the host's bulk wire format: "<n>\n" then n × ("<len>\n" <len bytes>) */
const dec = (blob) => {
    const out = []; const nl = blob.indexOf('\n'); const n = parseInt(blob.slice(0, nl), 10) || 0; let p = nl + 1;
    for (let i = 0; i < n; i++) { const e = blob.indexOf('\n', p); const len = parseInt(blob.slice(p, e), 10) || 0; p = e + 1; out.push(blob.slice(p, p + len)); p += len; }
    return out;
};
let inBulk = false, short = false;
const singles = [], bulks = [];
{
    const one = globalThis.host_module_get_param;
    globalThis.host_module_get_param = (k) => { if (!inBulk) singles.push(String(k)); return one(k); };
    const many = globalThis.host_module_get_params;
    globalThis.host_module_get_params = (blob) => {
        inBulk = true;
        try {
            bulks.push(dec(String(blob)));
            return short ? '1\n0\n' : many(blob);
        } finally { inBulk = false; }
    };
}
const enter = () => {
    tick(120);
    if (S.songView) r.chord();                       /* out of the song, by the same chord */
    S.sessionView = false; S.song.rev = -1; S.song.sr = [];
    tick(120);                                       /* (well apart: no double tap of Shift) */
    singles.length = 0; bulks.length = 0;
    /* the press alone: Shift + Note/Session (no tick: the tick's own prefetch is not the entry's) */
    cc(SHIFT, 127); cc(NOTE_SESSION, 127);
};
const songSingles = () => singles.filter((k) => /^song_/.test(k));

step('entering makes no single read of a song key, and one bulk read with the song in it', () => {
    enter();
    assert(S.songView, 'setup: not in the song');
    assert(!songSingles().length, 'single reads on entry: ' + songSingles().join(', '));
    const songBulks = bulks.filter((ks) => ks.some((k) => /^song_/.test(k)));
    assert(songBulks.length === 1, songBulks.length + ' bulk reads with song keys: ' + JSON.stringify(songBulks));
    for (const k of ['song_digest', 'song_sr', 'song_cs', 'song_pos'])
        assert(songBulks[0].includes(k), 'the bulk read lacks ' + k + ': ' + songBulks[0].join(','));
    cc(NOTE_SESSION, 0); cc(SHIFT, 0);
});

step('...and the song is there at once: its regions read', () => {
    enter();
    assert(S.song.sr.length === 2 && S.song.rev === 5, 'regions ' + S.song.sr.length + ', rev ' + S.song.rev);
    cc(NOTE_SESSION, 0); cc(SHIFT, 0);
});

step('a short bulk answer falls back to single reads, and the song still shows', () => {
    short = true;
    try {
        enter();
        assert(songSingles().includes('song_sr') && songSingles().includes('song_digest'), 'no fallback: ' + songSingles().join(', '));
        assert(S.song.sr.length === 2 && S.song.rev === 5, 'regions ' + S.song.sr.length + ', rev ' + S.song.rev);
    } finally { short = false; cc(NOTE_SESSION, 0); cc(SHIFT, 0); }
});

finish('test_song_entry_read');
}
main();
