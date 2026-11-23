/* tests/js/test_song_s2_mirror.mjs — the DSP's digest reaches S.song through the
 * real poll, and the list on the OLED draws it. */
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';

const lens = '4.1.2.1.1.1.1.1.1.1.1.1.1.1.1.1';
async function main() {
const { S, tick, chord, header, list } = await bootSong();
tick(2);

step('a song already in the DSP is read on entry', () => {
    rig.dsp.song_digest = '7 3 1 1 1 0 1|' + lens;
    rig.dsp.song_page_0 = '0:0:0:x.x.x.x.x.x.x.x;2:8:0:x.3.-.x.x.x.x.x;1:0:0:x.x.x.x.x.x.x.x;';
    chord();
    assert(S.song.rev === 7 && S.song.count === 3 && S.song.sel === 1, JSON.stringify(S.song));
    assert(S.song.loopSet && S.song.loopOn && S.song.loopA === 0 && S.song.loopB === 1, 'loop fields');
    assert(S.song.sec[1].cell[1] === 3 && S.song.sec[1].cell[0] === -1, 'cells ' + S.song.sec[1].cell);
    assert(S.song.sec[1].cell[2] === -2, 'a silent cell: ' + S.song.sec[1].cell[2]);
});

step('⭐⭐ the OLED lists number, scene and length; the header says where you are', () => {
    assert(header() === 'SECTIONS 1-16 | 2/3', 'header: ' + header());
    const l = list();
    assert(l && l.rows.length === 3, 'rows ' + JSON.stringify(l && l.rows));
    assert(l.rows[0].label === '01  A' && l.rows[0].value === '4 BAR', 'row 1 ' + JSON.stringify(l.rows[0]));
    assert(l.rows[1].label === '02  C*' && l.rows[1].value === '8 BAR', 'row 2 (a set length, a track pick) ' + JSON.stringify(l.rows[1]));
    assert(l.rows[2].label === '03  B' && l.rows[2].value === '1 BAR', 'row 3 ' + JSON.stringify(l.rows[2]));
    assert(l.sel === 1, 'list selection ' + l.sel);
});

step('⭐⭐ a changed digest reaches the mirror on a later poll', () => {
    rig.dsp.song_digest = '8 1 0 0 0 0 0|' + lens;
    rig.dsp.song_page_0 = '3:0:0:x.x.x.x.x.x.x.x;';
    S.songEditMs = -1e9;
    tick(12);
    assert(S.song.rev === 8 && S.song.count === 1 && S.song.sec[0].scene === 3, JSON.stringify(S.song));
    assert(!S.song.loopSet, 'the loop should be gone');
    assert(header() === 'SECTIONS 1-16 | 1/1', 'header: ' + header());
});

step('a section count across pages reads every page', () => {
    const sec = '1:0:0:x.x.x.x.x.x.x.x;';
    rig.dsp.song_digest = '9 17 16 0 0 0 0|' + lens;
    rig.dsp.song_page_0 = sec.repeat(16);
    rig.dsp.song_page_1 = sec;
    tick(12);
    assert(S.song.count === 17 && S.song.sec.length === 17, 'count ' + S.song.count);
});

step('a partial read keeps the old mirror (and retries)', () => {
    rig.dsp.song_digest = '10 18 0 0 0 0 0|' + lens;
    rig.dsp.song_page_1 = '';               /* page 2 did not arrive */
    tick(12);
    assert(S.song.rev === 9 && S.song.count === 17, 'believed a short read: ' + S.song.count);
    rig.dsp.song_page_1 = '1:0:0:x.x.x.x.x.x.x.x;'.repeat(2);
    tick(12);
    assert(S.song.rev === 10 && S.song.count === 18, 'did not retry: ' + S.song.count);
});

step('a digest read just after a local edit is not believed', () => {
    S.songEditMs = Date.now();
    S.songEditMs = S.clockMs;
    rig.dsp.song_digest = '11 1 0 0 0 0 0|' + lens;
    rig.dsp.song_page_0 = '3:0:0:x.x.x.x.x.x.x.x;';
    tick(1);
    assert(S.song.rev === 10, 'the echo window did not hold: ' + S.song.rev);
});

finish('song S2 — the digest reaches S.song');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
