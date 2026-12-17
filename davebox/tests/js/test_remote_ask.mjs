/* tests/js/test_remote_ask.mjs — what the browser asks this UI to do, through
 * the real tick: a request counted in state_snapshot is read, run by the
 * device's own function, and answered in ui_ans — once, with the reason when
 * it was refused. The song (from a view that is not the song screen), Undo,
 * and a track's instrument, type and effects. */
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';
import { soundSetGeneratorScanForTest } from '../../ui/ui_sound.mjs';
import { markJsUndo, markJsUndoPatch, noteUndoUnit, forgetUndo } from '../../ui/ui_state.mjs';

async function main() {
const r = await bootSong();
const { S, tick } = r;

/* ---- the engine: the song digest, one answer an edit ---- */
let rev = 1, seq = 5, ud = 3, owner = 0, loop = [0, 0, 0, 0];
const digest = (err) => { rig.dsp.song_digest = [rev, 96, ...loop, 0, err || 0, seq, ud, owner].join(' ') + '|'; };
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|new|split|combine|unique|paste|out|blank|color|undo|redo)$/;
let refuse = 0, quiet = false;
const N = -1;
const regions = (l) => { rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join(''); };
const asks = [];
rig.dsp.state_snapshot = '';
const snapshot = () => { const v = new Array(70).fill('0'); for (let t = 0; t < 8; t++) v[17 + t] = '255';
    v[0] = S.playing ? '1' : '0'; v[56] = '255'; v[69] = String(asks.length); rig.dsp.state_snapshot = v.join(' '); };
const answers = [];
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (k === 'ui_ans') { const last = String(v).split('~').pop().split(' '); answers.push([last[0], +last[1], last.slice(2).join(' ')]); }
        if (!ANSWERED.test(k) || quiet) return;
        seq++;
        if (!refuse) { rev++; if (!/undo|redo/.test(k)) { ud++; owner = 2; } }
        digest(refuse); refuse = 0;
    };
}
const THREE = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 32, 32, 1, 3, [N, N, N, N, N, N, N, N]], [3, 80, 16, 0, 1, [2, N, N, N, N, N, N, N]]];
const take = () => { const w = rig.writes.map(([k, v]) => k + '=' + v); rig.writes.length = 0; return w; };
let n = 0;
/* one request, as the browser writes it; answers [code, text] */
const ask = (t, ticks) => {
    const id = 'b' + (++n);
    rig.dsp['ui_ask_' + asks.length] = id + ' ' + t;
    asks.push(t);
    S.songEditMs = -1e9;
    rig.writes.length = 0; answers.length = 0;
    for (let i = 0; i < (ticks || 40); i++) { snapshot(); tick(); }
    const mine = answers.filter((a) => a[0] === id);
    assert(mine.length === 1, t + ': ' + mine.length + ' answers');
    return [mine[0][1], mine[0][2]];
};
const wrote = (k) => rig.writes.filter(([x]) => x === k).map(([, v]) => v).join(',');
const is = (got, want, m) => assert(JSON.stringify(got) === JSON.stringify(want), m + ': ' + JSON.stringify(got));

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions(THREE); digest(); snapshot();
/* a request from before this UI was up */
rig.dsp.ui_ask_0 = 'old len 1 16'; asks.push('old'); snapshot();
tick(20);

step('⭐ what was asked before this UI was up is not run', () => {
    assert(!answers.length && !wrote('song_len'), 'it ran: ' + JSON.stringify(rig.writes));
});
step('⭐⭐ a region resized from Session View: the song read afresh, one write, answered done', () => {
    assert(S.sessionView && !S.songView, 'setup: not on the song screen');
    is(ask('len 1 16'), [0, ''], 'answer');
    assert(wrote('song_len') === '0 16', 'wrote ' + wrote('song_len'));
});
step('⭐⭐ its length stops at the next region, as on the Move', () => {
    ask('len 1 400');                                  /* (the mirror is read again: 32 is what it has) */
    assert(wrote('song_len') === '', 'wrote ' + wrote('song_len'));
    ask('len 2 400');
    assert(wrote('song_len') === '32 48', 'wrote ' + wrote('song_len'));
});
step('⭐⭐ refused by the engine: the answer says why', () => {
    refuse = 23;
    const a = ask('split 1 16');
    assert(wrote('song_split') === '16', 'wrote ' + wrote('song_split'));
    is(a, [1, 'CAN NOT SPLIT|SONG FULL|128 REGIONS'], 'answer');
});
step('⭐⭐ refused before it was sent: the answer says why, and nothing is written', () => {
    const a = ask('split 1 0');
    assert(wrote('song_split') === '', 'wrote');
    is(a, [1, 'CAN NOT SPLIT|AT THE START'], 'answer');
});
step('⭐ a region that has gone is said so', () => {
    const a = ask('del 9 0');
    assert(a[0] === 1 && /changed/.test(a[1]) && !wrote('song_clr') && !wrote('song_rm'), JSON.stringify(a));
});
step('⭐⭐ never answered: one answer still comes', () => {
    quiet = true;
    const a = ask('color 1 3', 800);
    quiet = false;
    is(a, [1, 'CAN NOT COLOR|NO ANSWER'], 'answer');
});
step('⭐⭐ Merge and Make unique wait for the transport; the rest do not', () => {
    S.playing = true;
    is(ask('merge 1 2'), [1, 'Stop playback first'], 'merge');
    is(ask('uniq 1'), [1, 'Stop playback first'], 'uniq');
    assert(!wrote('song_combine') && !wrote('song_unique'), 'wrote');
    is(ask('color 1 3'), [0, ''], 'color');
    S.playing = false;
    ask('merge 2 1');
    assert(wrote('song_combine') === '32 0', 'the first named gives the color: ' + wrote('song_combine'));
    S.songBake = null;
});
step('⭐⭐ delete, with and without the gap closed', () => {
    ask('del 1 1'); assert(wrote('song_rm') === '-1 0 32', 'rm ' + wrote('song_rm'));
    ask('del 1 0'); assert(wrote('song_clr') === '-1 0 32', 'clr ' + wrote('song_clr'));
});
step('⭐⭐ a region moved and copied; onto itself is nothing', () => {
    ask('move 3 64 0'); assert(wrote('song_paste') === '80 64 0 1', wrote('song_paste'));
    ask('copy 1 64 1'); assert(wrote('song_paste') === '0 64 1 0', wrote('song_paste'));
    is(ask('move 1 0 0'), [0, ''], 'same place'); assert(!wrote('song_paste'), 'wrote');
});
step('⭐⭐ a clip and a scene linked: each ends its gesture, so each is its own Undo step', () => {
    ask('link 64 2 1');
    is(rig.writes.filter(([k]) => /^song_link/.test(k)), [['song_link', '64 2 1'], ['song_link_done', '']], 'link');
    ask('linkrow 64 1');
    is(rig.writes.filter(([k]) => /^song_link/.test(k)), [['song_link_row', '64 1'], ['song_link_done', '']], 'row');
});
step('⭐ empty region, insert, a track out, an empty clip in a unique region only', () => {
    ask('new 64 64'); assert(wrote('song_new') === '64 16', 'new stops at the next region: ' + wrote('song_new'));
    ask('ins 0 16'); assert(wrote('song_ins') === '-1 0 16', wrote('song_ins'));
    ask('out 1 1'); assert(wrote('song_out') === '0 1', wrote('song_out'));
    ask('blank 2 5'); assert(wrote('song_blank') === '32 5', wrote('song_blank'));
    assert(ask('blank 1 5')[0] === 1 && !wrote('song_blank'), 'a linked region took an empty clip');
});
step('⭐⭐ Play jumps at Launch Quantize while the song runs, else starts', () => {
    rig.dsp.song_pos = '0 0 0'; S.launchQuant = 4;
    ask('play 32'); assert(wrote('song_play') === '32' && !wrote('song_jump'), 'stopped');
    rig.dsp.song_pos = '1 4 0'; S.playing = true;
    ask('play 32'); assert(wrote('song_jump') === '32' && !wrote('song_play'), 'running');
    S.playing = false; rig.dsp.song_pos = '0 0 0';
});
step('⭐⭐ the loop: set turns it on; off; cleared', () => {
    ask('loop 0 32'); assert(wrote('song_loop') === '0 32' && wrote('song_loop_on') === '1', 'set');
    loop = [1, 1, 0, 32]; digest();
    ask('loopon 0'); assert(wrote('song_loop_on') === '0', 'off');
    ask('loopclr'); assert(rig.writes.some(([k]) => k === 'song_loop_clear'), 'clear');
    loop = [0, 0, 0, 0]; digest();
    assert(ask('loopon 1')[0] === 1 && !wrote('song_loop_on'), 'no loop to turn on');
});
step('⭐⭐ a region looped for its clips; Play here lets go of it', () => {
    ask('aud 2'); assert(wrote('song_aud') === '32 64', wrote('song_aud'));
    ask('aud 0'); assert(wrote('song_aud') === '-1', wrote('song_aud'));
    ask('aud 2');
    S.sessionView = false; S.songView = true; rig.writes.length = 0;
    r.cc(85, 127); r.cc(85, 0); tick(2);
    assert(wrote('song_aud') === '-1' && wrote('song_play') === '0', JSON.stringify(rig.writes.filter(([k]) => /^song/.test(k))));
    S.songView = false; S.sessionView = true;
});
step('⭐⭐ Undo of a song edit goes out as the song\'s and turns the button; a clip\'s as before', () => {
    ask('color 1 5');
    S.songEditMs = -1e9;
    ask('undo');
    assert(wrote('song_undo') === '' && rig.writes.some(([k]) => k === 'song_undo') && !rig.writes.some(([k]) => k === 'undo_restore'), 'undo');
    assert(S.redoJs && S.redoJs.kind === 'song' && !S.undoJs, 'the button');
    ask('redo'); assert(rig.writes.some(([k]) => k === 'song_redo'), 'redo');
    owner = 1; digest();
    ask('undo'); assert(rig.writes.some(([k]) => k === 'undo_restore') && !rig.writes.some(([k]) => k === 'song_undo'), 'clip');
});
step('⭐⭐ a refused song Undo leaves the step on the button', () => {
    ask('color 1 6');
    refuse = 19;
    const a = ask('undo');
    assert(a[0] === 1 && S.undoJs && S.undoJs.kind === 'song', JSON.stringify(a));
});
step('⭐ the song in hand on the Move: not edited under it', () => {
    S.songHeld = { rs: 0, pos: 0, assigned: new Array(8).fill(-1) };
    const a = ask('len 1 16');
    S.songHeld = null;
    assert(a[0] === 1 && !wrote('song_len'), JSON.stringify(a));
});
step('⭐ the long job\'s card reaches the browser, and goes', () => {
    S.songBake = { phase: 'send', lines: ['RENDERING AUDIO', 'Track 2'], list: [{ t: 1 }], i: 0, a: 0, b: 1, shown: 'x' };
    S.playing = true; rig.writes.length = 0; snapshot(); tick(1);
    assert(/^RENDERING AUDIO\|/.test(wrote('ui_busy')), 'busy: ' + wrote('ui_busy'));
    S.songBake = null; S.resampleTake = null; S.playing = false; rig.writes.length = 0; snapshot(); tick(4);
    assert(rig.writes.some(([k, v]) => k === 'ui_busy' && v === ''), 'it stayed');
});
step('⭐ a merge with no Audio to render shows no render card', () => {
    S.songBake = { phase: 'list', lines: null, list: [], i: 0, a: 0, b: 1, shown: '' };
    S.playing = true; rig.writes.length = 0; snapshot(); tick(1);
    assert(!rig.writes.some(([k, v]) => k === 'ui_busy' && v), 'busy: ' + wrote('ui_busy'));
    S.songBake = null; S.resampleTake = null; S.playing = false; snapshot(); tick(4);
});
step('⭐ no project yet: refused, not run', () => {
    S.awaitingProjectSelect = true;
    const a = ask('len 1 16');
    S.awaitingProjectSelect = false;
    assert(a[0] === 1 && !wrote('song_len'), JSON.stringify(a));
});

/* ---- sound ---- */
const chain = {};
const sets = [];
globalThis.shadow_set_param = (s, k, v) => { sets.push(s + '/' + k + '=' + v); chain[s + '/' + k] = String(v); return 1; };
globalThis.shadow_get_param = (s, k) => chain[s + '/' + k] || '';
globalThis.host_seed_module_defaults = () => {};
globalThis.host_module_dir = () => '';
soundSetGeneratorScanForTest(() => [{ id: 'obxd', name: 'OB-Xd', path: '/m/obxd/dsp.so' }, { id: 'dexed', name: 'Dexed', path: '/m/dexed/dsp.so' }]);
const leg = (track, comp) => { S.trackMacros[track] = new Array(8).fill(null); S.trackMacros[track][0] = { v: 0, legs: [{ kind: 'chain', comp, key: 'cutoff', lo: 0, hi: 1 }] }; };
const snd = (t, k) => { sets.length = 0; return ask(t, k); };
const setsOf = (k) => sets.filter((x) => x.indexOf(k) >= 0).join(',');

step('⭐⭐ an instrument chosen for a track that is not on the screen', () => {
    chain['3/synth:module'] = 'obxd';
    is(snd('inst 3 4 dexed'), [0, ''], 'answer');
    assert(setsOf('synth:module') === '3/synth:module=dexed', setsOf('synth:module'));
});
step('⭐⭐ macros on it: asked first, nothing done; Yes clears them and loads', () => {
    chain['3/synth:module'] = 'obxd'; leg(3, 'synth');
    is(snd('inst 3 4 dexed'), [2, 'Clears 1 macro target on this track'], 'asks');
    assert(!setsOf('synth:module') && S.trackMacros[3][0], 'it did it already');
    is(snd('inst 3 4 dexed yes'), [0, ''], 'yes');
    assert(setsOf('synth:module') === '3/synth:module=dexed' && !S.trackMacros[3][0], 'yes did not');
    assert(/knob_1_clear/.test(setsOf('knob_1')), 'the engine still drives the old macro: ' + sets.join(' '));
});
step('⭐ a module that is not installed is not loaded', () => {
    const a = snd('inst 3 4 nope'); assert(a[0] === 1 && !setsOf(':module'), JSON.stringify(a));
});
step('⭐⭐ a Move instrument another track has is refused; a free one is taken', () => {
    S.trackRoute[0] = 1; S.trackChannel[0] = 1; S.trackRoute[3] = 0;
    is(snd('inst 3 0'), [1, 'Track 1 has Move 1'], 'taken');
    assert(S.trackRoute[3] === 0, 'route moved');
    is(snd('inst 3 1'), [0, ''], 'free');
    assert(S.trackRoute[3] === 1 && S.trackChannel[3] === 2, 'route ' + S.trackRoute[3] + ' ch ' + S.trackChannel[3]);
});
step('⭐⭐ from a Move instrument to a Schwung one: the track turns, then it loads', () => {
    is(snd('inst 3 4 obxd'), [0, ''], 'answer');
    assert(S.trackRoute[3] === 0 && setsOf('synth:module') === '3/synth:module=obxd', S.trackRoute[3] + ' ' + setsOf('synth:module'));
});
step('⭐⭐ an effect removed, and one moved', () => {
    chain['3/fx1:module'] = 'verb';
    is(snd('mod 3 fx1 -'), [0, ''], 'remove'); assert(setsOf('fx1:module') === '3/fx1:module=', setsOf('fx1:module'));
    is(snd('fxmove 3 fx2 1'), [0, ''], 'move'); assert(setsOf('fx:move') === '3/fx:move=2>1', sets.join(' '));
    assert(snd('mod 3 move_fx:1:fx1 -')[0] === 1 && !setsOf(':module'), 'a bus this track does not play');
});
step('⭐⭐ a type change: refused while playing, asked when notes go, then done in its own time', () => {
    S.playing = true; assert(snd('inst 3 61')[0] === 1 && !S.pendingTrackConvert, 'playing'); S.playing = false;
    assert(snd('inst 3 61')[0] === 2 && !S.pendingTrackConvert, 'asks');
    rig.dsp.t3_pad_mode = '4';                         /* (the engine converts) */
    is(snd('inst 3 61 yes', 80), [0, ''], 'yes');
    assert(S.trackPadMode[3] === 4, 'mode ' + S.trackPadMode[3]);
});
step('⭐⭐ Conductor: one only', () => {
    S.conductorTrack = 6; S.trackPadMode[6] = 2;
    const a = snd('inst 4 50'); assert(a[0] === 1 && /Track 7/.test(a[1]), JSON.stringify(a));
});
step('⭐ what the pickers list', () => {
    is(snd('cat'), [0, ''], 'answer');
    assert(/^synth.*~fx.*~midi/.test(wrote('ui_cat')), wrote('ui_cat'));
});
step('⭐ something not known is answered too', () => { assert(ask('dance')[0] === 1, 'no'); });
step('⭐⭐ a name every object has is not a verb, and the next request is still answered', () => {
    for (const v of ['toString', 'constructor', 'valueOf', 'hasOwnProperty', '__proto__']) assert(ask(v + ' 1 16')[0] === 1, v);
    is(ask('cat'), [0, ''], 'after');
});
step('⭐⭐ Undo of a step only this UI holds (a chord, a macro): taken back here, the engine told nothing', () => {
    owner = 1; digest();
    let undone = 0, redone = 0;
    for (const own of [1, 2]) {                        /* the engine's step a clip's, then the song's */
        owner = own; digest();
        markJsUndo('chords', () => undone++, () => redone++);
        const sent = () => rig.writes.filter(([k]) => /^(undo|redo)_restore$|^song_(undo|redo)$/.test(k));
        is(ask('undo'), [0, ''], 'undo');
        assert(!sent().length, 'sent ' + JSON.stringify(sent()));
        assert(undone === own && !S.undoJs && S.redoJs && S.redoJs.kind === 'chords', 'the button turned');
        is(ask('redo'), [0, ''], 'redo');
        assert(!sent().length, 'redo sent ' + JSON.stringify(sent()));
        assert(redone === own && S.undoJs && S.undoJs.kind === 'chords' && !S.redoJs, 'and back');
        /* a second press the other way finds nothing there: the button says so, and
         * neither the engine's restore nor the song's step goes out (the browser's
         * buttons are always enabled, so a double click does this) */
        is(ask('redo'), [1, 'Nothing to redo'], 'redo with only an undo held');
        assert(!sent().length, 'a redo with only an undo held sent ' + JSON.stringify(sent()));
        is(ask('undo'), [0, ''], 'undo again');
        is(ask('undo'), [1, 'Nothing to undo'], 'a second undo');
        assert(!sent().length, 'a second undo sent ' + JSON.stringify(sent()));
        assert(undone === own + 1 && S.redoJs && S.redoJs.kind === 'chords', 'the second undo took something back');
        ask('redo');
        undone = own; redone = own;                    /* the count the next pass expects */
    }
    forgetUndo();
});
step('⭐⭐ Undo of the engine\'s clip step the button holds: as the button, what rides on it too', () => {
    owner = 1; digest();
    noteUndoUnit();
    let patch = 0;
    markJsUndoPatch('mode', () => patch--, () => patch++);
    is(ask('undo'), [0, ''], 'undo');
    assert(rig.writes.some(([k]) => k === 'undo_restore'), 'restore sent');
    assert(patch === -1 && !S.undoAvailable && S.redoAvailable, 'the patch and the button: ' + patch);
    is(ask('redo'), [0, ''], 'redo');
    assert(rig.writes.some(([k]) => k === 'redo_restore') && patch === 0 && S.undoAvailable && !S.redoAvailable, 'redo: ' + patch);
    forgetUndo();
});
step('⭐ a step the button does not know of: the engine is still asked, as before', () => {
    owner = 1; digest();
    forgetUndo();
    is(ask('undo'), [0, ''], 'undo');
    assert(rig.writes.some(([k]) => k === 'undo_restore'), 'sent');
});
step('⭐⭐ Undo of a snapshot recall: taken back as the button does, and answered as done', () => {
    owner = 2; digest();
    const was = globalThis.host_snapshot_recall;
    let ok = false;
    globalThis.host_snapshot_recall = () => JSON.stringify({ ok, pending: false, restored: 1 });
    try {
        S.undoSnapshot = { n: 2, before: '/x/before', after: '/x/after', track: -1 };
        let a = ask('undo');
        assert(a[0] === 1 && S.undoSnapshot, 'a recall that failed is said: ' + JSON.stringify(a));
        ok = true;
        a = ask('undo');
        const sent = rig.writes.filter(([k]) => k === 'song_undo' || k === 'undo_restore');
        assert(!sent.length, 'no edit sent: ' + JSON.stringify(sent));
        is(a, [0, ''], 'done');
        assert(!S.undoSnapshot && S.redoSnapshot, 'the button turned');
        is(ask('redo'), [0, ''], 'redo');
        assert(S.undoSnapshot && !S.redoSnapshot, 'and back');
    } finally { globalThis.host_snapshot_recall = was; S.undoSnapshot = null; S.redoSnapshot = null; }
});
finish('test_remote_ask');
}
main();
