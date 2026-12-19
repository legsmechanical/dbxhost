// The extra-keys pump end to end: a real WebSocket, the host's side of the
// param channel played by fakeHost (component_reads_test.go), and the notify
// ring played by a byte slice. Each test asks one thing the browser sees: is
// the extra key in a param_update, and does a changed value reach it.

package main

import (
	"context"
	"io"
	"log/slog"
	"net/http/httptest"
	"reflect"
	"strings"
	"testing"
	"time"

	"nhooyr.io/websocket"
	"nhooyr.io/websocket/wsjson"
)

// extrasHost is an instrument whose widget names "prog" (no cell of its own)
// and the live "peak" (a chain_params entry, driven by the module), beside an
// ordinary param.
func extrasHost(withState bool) *fakeHost {
	ans := map[string]string{
		"synth_module":       "demo",
		"synth:ui_hierarchy": `{"levels":{"root":{"params":["cut"]}}}`,
		"synth:chain_params": `[
			{"key":"cut","name":"Cut","type":"float"},
			{"key":"peak","type":"float","access":"read","live":true},
			{"key":"view","type":"string","access":"read","viz":{"kind":"custom:roll","extra_keys":["prog","peak"]}}
		]`,
		"synth:cut":            "0.25",
		"synth:view":           "v",
		"synth:prog":           "A",
		"synth:peak":           "0.1", // the base
		"synth:peak:effective": "0.9", // what the module is doing
	}
	if withState {
		ans["synth:state"] = `{"cut":0.25,"view":"v","peak":0.1}`
	}
	return &fakeHost{asked: map[string]int{}, answers: ans}
}

func (h *fakeHost) set(key, val string) { h.mu.Lock(); h.answers[key] = val; h.mu.Unlock() }

func dialExtras(t *testing.T, ctx context.Context, host *fakeHost) (*RemoteUI, *websocket.Conn, func()) {
	t.Helper()
	shm := &ShmParams{data: make([]byte, shmParamSize)}
	hctx, hcancel := context.WithCancel(ctx)
	go host.serve(hctx, shm)
	ru := NewRemoteUI(shm, nil, t.TempDir(), slog.New(slog.NewTextHandler(io.Discard, nil)))
	srv := httptest.NewServer(ru)
	conn, _, err := websocket.Dial(ctx, "ws"+strings.TrimPrefix(srv.URL, "http"), nil)
	if err != nil {
		t.Fatal(err)
	}
	return ru, conn, func() { conn.Close(websocket.StatusNormalClosure, ""); srv.Close(); hcancel() }
}

// values reads param_updates for d, folding them in arrival order, and returns
// the last value seen per key.
func values(ctx context.Context, t *testing.T, conn *websocket.Conn, d time.Duration) map[string]string {
	t.Helper()
	got := map[string]string{}
	rctx, cancel := context.WithTimeout(ctx, d)
	defer cancel()
	for {
		var m struct {
			Type   string
			Params map[string]string
		}
		if err := wsjson.Read(rctx, conn, &m); err != nil {
			return got
		}
		if m.Type == "param_update" {
			for k, v := range m.Params {
				got[k] = v
			}
		}
	}
}

// waitFor reads until key arrives with want, or fails.
func waitFor(ctx context.Context, t *testing.T, conn *websocket.Conn, key, want string, d time.Duration) {
	t.Helper()
	rctx, cancel := context.WithTimeout(ctx, d)
	defer cancel()
	last := "(never sent)"
	for {
		var m struct {
			Type   string
			Params map[string]string
		}
		if err := wsjson.Read(rctx, conn, &m); err != nil {
			t.Fatalf("%s never arrived as %q within %v (last: %q)", key, want, d, last)
		}
		if m.Type != "param_update" {
			continue
		}
		if v, ok := m.Params[key]; ok {
			last = v
			if v == want {
				return
			}
		}
	}
}

// Every path that sends a component's initial values sends its extra keys:
// the page's subscribe (to the slot or to one component), the Sound view's
// per-component request, with and without a "state" snapshot. A live extra
// arrives as its driven value and stays that way — the base read for the
// declared param must not land after it.
func TestExtrasArriveWithInitialValues(t *testing.T) {
	reqs := []map[string]any{
		{"type": "subscribe", "slot": 0},
		{"type": "subscribe", "slot": 0, "component": "synth"},
		{"type": "get_hierarchy", "slot": 0, "component": "synth"},
	}
	for _, withState := range []bool{false, true} {
		for _, req := range reqs {
			name := req["type"].(string)
			if req["component"] != nil {
				name += "/component"
			}
			if withState {
				name += "/state"
			}
			t.Run(name, func(t *testing.T) {
				t.Parallel()
				ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
				defer cancel()
				_, conn, done := dialExtras(t, ctx, extrasHost(withState))
				defer done()
				if err := wsjson.Write(ctx, conn, req); err != nil {
					t.Fatal(err)
				}
				got := values(ctx, t, conn, 1500*time.Millisecond)
				if got["synth:cut"] != "0.25" {
					t.Fatalf("the ordinary value never arrived: %v", got)
				}
				if got["synth:prog"] != "A" {
					t.Errorf("extra key prog: %q, want A (values: %v)", got["synth:prog"], got)
				}
				if got["synth:peak"] != "0.9" {
					t.Errorf("live extra key peak: %q, want its :effective 0.9 (values: %v)", got["synth:peak"], got)
				}
			})
		}
	}
}

// fakeNotify plays the shim's side of the notify ring.
type fakeNotify struct{ ring *ShmWebParamNotifyRing }

func newFakeNotify() *fakeNotify {
	return &fakeNotify{ring: &ShmWebParamNotifyRing{data: make([]byte, notifyRingSize)}}
}

func (f *fakeNotify) push(slot uint8, key, value string) {
	d := f.ring.data
	off := webEntryStart
	d[off+webEntrySlot] = slot
	copy(d[off+webEntryKey:off+webEntryKey+webKeyLen], make([]byte, webKeyLen))
	copy(d[off+webEntryKey:], key)
	copy(d[off+webEntryValue:off+webEntryValue+webValueLen], make([]byte, webValueLen))
	copy(d[off+webEntryValue:], value)
	d[webRingOffWriteIdx] = 1
	d[webRingOffReady]++ // last: the reader takes the entry once it sees this
}

// A change to any of a component's params re-reads its extra keys: they are
// derived from the edit, and no write ever names them. The heartbeat is NOT
// running here, so only the change can have carried the new value.
func TestExtrasFollowAParamChange(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := extrasHost(false)
	ru, conn, done := dialExtras(t, ctx, host)
	defer done()
	notify := newFakeNotify()
	ru.notifyRing = notify.ring
	go ru.notifyLoop(ctx)

	if err := wsjson.Write(ctx, conn, map[string]any{"type": "subscribe", "slot": 0, "component": "synth"}); err != nil {
		t.Fatal(err)
	}
	waitFor(ctx, t, conn, "synth:prog", "A", 3*time.Second)

	host.set("synth:prog", "B") // the module recomputed it from the edit below
	notify.push(0, "synth:cut", "0.5")
	waitFor(ctx, t, conn, "synth:prog", "B", 2*time.Second)
}

// What no write announces (the transport, a worker thread) arrives on the
// heartbeat, once, and an unchanged value is not sent again.
func TestExtrasHeartbeatCarriesUnannouncedChanges(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := extrasHost(false)
	ru, conn, done := dialExtras(t, ctx, host)
	defer done()

	if err := wsjson.Write(ctx, conn, map[string]any{"type": "subscribe", "slot": 0, "component": "synth"}); err != nil {
		t.Fatal(err)
	}
	waitFor(ctx, t, conn, "synth:prog", "A", 3*time.Second)

	// What the 2 s slot poll records about the slot (its reads skip a busy
	// channel, as the subscribe's sweep may still be running), then the
	// heartbeat.
	cache := &slotCache{params: map[string]string{}, hierarchies: map[string]string{}, modules: map[string]string{}}
	for len(ru.loadedSlotComps(0)) == 0 {
		if ctx.Err() != nil {
			t.Fatal("the slot poll never saw the instrument")
		}
		ru.pollSlot(ctx, 0, cache)
		time.Sleep(10 * time.Millisecond)
	}
	go ru.extrasHeartbeatLoop(ctx)

	host.set("synth:prog", "C")
	host.set("synth:peak:effective", "0.4")
	waitFor(ctx, t, conn, "synth:prog", "C", 2*time.Second)

	// Nothing moved since: two more heartbeats send no extra key at all.
	got := values(ctx, t, conn, 3*extrasHeartbeat)
	for _, k := range []string{"synth:prog", "synth:peak"} {
		if v, ok := got[k]; ok {
			t.Errorf("an unchanged extra was sent again: %s=%q", k, v)
		}
	}
}

// Nobody subscribed to the slot: the heartbeat never touches the channel.
func TestExtrasHeartbeatReadsNothingUnwatched(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := extrasHost(false)
	ru, _, done := dialExtras(t, ctx, host)
	defer done()
	ru.setSlotLoaded(0, []string{"synth"})
	for i := 0; i < 3; i++ {
		ru.extrasHeartbeatTick(ctx)
	}
	time.Sleep(100 * time.Millisecond)
	if n := host.count("synth:prog") + host.count("synth:chain_params"); n != 0 {
		t.Fatalf("an unwatched slot cost %d reads", n)
	}
}

// The declared key list is cached per component until its MODULE changes: the
// slot poll that sees a different module drops it, so the next push reads the
// new module's declaration, not the old one's.
func TestExtrasFollowAModuleSwap(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := extrasHost(false)
	ru, _, done := dialExtras(t, ctx, host)
	defer done()

	cache := &slotCache{params: map[string]string{}, hierarchies: map[string]string{}, modules: map[string]string{}}
	poll := func(want string) {
		for cache.modules["synth"] != want {
			if ctx.Err() != nil {
				t.Fatalf("the slot poll never saw module %q", want)
			}
			ru.pollSlot(ctx, 0, cache)
			time.Sleep(10 * time.Millisecond)
		}
	}
	poll("demo")
	if got := ru.declaredExtras(0, "synth").keys; !reflect.DeepEqual(got, []string{"prog", "peak"}) {
		t.Fatalf("first module's extras = %v", got)
	}

	host.set("synth_module", "other")
	host.set("synth:chain_params", `[{"key":"x","viz":{"extra_keys":["swapped"]}}]`)
	poll("other")
	if got := ru.declaredExtras(0, "synth").keys; !reflect.DeepEqual(got, []string{"swapped"}) {
		t.Fatalf("after the swap, extras = %v, want the new module's [swapped]", got)
	}
}

// busInsertHost is an effect at a Move track's insert block and another at a
// Master FX position, each with a widget naming the extra key "meter" and a
// "mix" param a write to "drive" moves (a macro).
func busInsertHost() *fakeHost {
	ans := map[string]string{}
	for _, comp := range []string{"move_fx:2:fx3", "master_fx:fx1"} {
		ans[comp+":module"] = "/data/UserData/schwung/modules/audio_fx/demo/demo.so"
		ans[comp+":ui_hierarchy"] = `{"levels":{"root":{"params":["drive","mix"]}}}`
		ans[comp+":chain_params"] = `[
			{"key":"drive","name":"Drive","type":"float"},
			{"key":"mix","name":"Mix","type":"float"},
			{"key":"view","type":"string","access":"read","viz":{"kind":"custom:meter","extra_keys":["meter"]}}
		]`
		ans[comp+":drive"] = "0.1"
		ans[comp+":mix"] = "0.2"
		ans[comp+":view"] = "v"
		ans[comp+":meter"] = "A"
	}
	for _, fx := range []string{"fx2", "fx3", "fx4"} {
		ans["master_fx:"+fx+":module"] = ""
	}
	h := &fakeHost{asked: map[string]int{}, answers: ans, takeSets: true}
	h.onSet = func(h *fakeHost, key, val string) {
		if comp, ok := strings.CutSuffix(key, ":drive"); ok {
			h.answers[comp+":mix"] = "0.9" // the module's macro, under h.mu
		}
	}
	return h
}

func (ru *RemoteUI) busInsertLoaded(comp string) bool {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	return ru.masterFxLoaded[comp]
}

// subscribeBusInsert opens the page a bus insert block's panel opens: a Move
// track's block subscribes to that one component on position 0, the Master FX
// pop-out to the Master FX.
func subscribeBusInsert(ctx context.Context, t *testing.T, conn *websocket.Conn, comp string) {
	t.Helper()
	msg := map[string]any{"type": "subscribe", "slot": 0, "component": comp}
	if strings.HasPrefix(comp, "master_fx:") {
		msg = map[string]any{"type": "subscribe_master_fx"}
	}
	if err := wsjson.Write(ctx, conn, msg); err != nil {
		t.Fatal(err)
	}
	waitFor(ctx, t, conn, comp+":meter", "A", 3*time.Second)
}

// A module's panel on a Move track's insert block or on the Master FX is kept
// current as one on a chain position is: its extra keys follow a change to the
// block's params and the heartbeat, and a write's side effects (a macro) reach
// it. All three skipped these blocks: a meter or a macro's targets sat at the
// values the panel opened with.
func TestExtrasReachBusInsertPanels(t *testing.T) {
	for _, comp := range []string{"move_fx:2:fx3", "master_fx:fx1"} {
		comp := comp
		t.Run(comp+"/a change", func(t *testing.T) {
			t.Parallel()
			ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
			defer cancel()
			host := busInsertHost()
			ru, conn, done := dialExtras(t, ctx, host)
			defer done()
			notify := newFakeNotify()
			ru.notifyRing = notify.ring
			go ru.notifyLoop(ctx)
			subscribeBusInsert(ctx, t, conn, comp)

			host.set(comp+":meter", "B")
			notify.push(0, comp+":drive", "0.5")
			waitFor(ctx, t, conn, comp+":meter", "B", 2*time.Second)
		})
		t.Run(comp+"/the heartbeat", func(t *testing.T) {
			t.Parallel()
			ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
			defer cancel()
			host := busInsertHost()
			ru, conn, done := dialExtras(t, ctx, host)
			defer done()
			subscribeBusInsert(ctx, t, conn, comp)
			if strings.HasPrefix(comp, "master_fx:") {
				cache := &slotCache{params: map[string]string{}, hierarchies: map[string]string{}, modules: map[string]string{}}
				for !ru.busInsertLoaded(comp) {
					if ctx.Err() != nil {
						t.Fatal("the Master FX poll never saw the effect")
					}
					ru.pollMasterFx(ctx, cache)
					time.Sleep(10 * time.Millisecond)
				}
			}
			go ru.extrasHeartbeatLoop(ctx)

			host.set(comp+":meter", "C")
			waitFor(ctx, t, conn, comp+":meter", "C", 2*time.Second)
		})
		t.Run(comp+"/a write's side effects", func(t *testing.T) {
			t.Parallel()
			ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
			defer cancel()
			host := busInsertHost()
			_, conn, done := dialExtras(t, ctx, host)
			defer done()
			subscribeBusInsert(ctx, t, conn, comp)

			msg := map[string]any{"type": "set_param", "slot": 0, "key": comp + ":drive", "value": "0.7"}
			if strings.HasPrefix(comp, "master_fx:") {
				msg = map[string]any{"type": "set_master_fx_param", "key": comp + ":drive", "value": "0.7"}
			}
			if err := wsjson.Write(ctx, conn, msg); err != nil {
				t.Fatal(err)
			}
			waitFor(ctx, t, conn, comp+":mix", "0.9", 2*time.Second)
		})
	}
}

// A page on position 0 with no Move-track block open (the first track's
// instrument, say) costs those blocks nothing: the heartbeat never asks them,
// and neither a change on the notify ring nor a write to one re-reads it for
// a page that is not showing it.
func TestUnopenedBusInsertsCostNoReads(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := busInsertHost()
	ru, conn, done := dialExtras(t, ctx, host)
	defer done()
	notify := newFakeNotify()
	ru.notifyRing = notify.ring
	go ru.notifyLoop(ctx)
	if err := wsjson.Write(ctx, conn, map[string]any{"type": "subscribe", "slot": 0}); err != nil {
		t.Fatal(err)
	}
	// (no read here: a read that times out closes the socket)
	time.Sleep(500 * time.Millisecond)
	for i := 0; i < 3; i++ {
		ru.extrasHeartbeatTick(ctx)
	}
	notify.push(0, "move_fx:2:fx3:drive", "0.5")
	if err := wsjson.Write(ctx, conn, map[string]any{"type": "set_param", "slot": 0, "key": "move_fx:2:fx3:drive", "value": "0.6"}); err != nil {
		t.Fatal(err)
	}
	time.Sleep(3 * refetchDebounce)
	n := 0
	for _, k := range []string{"meter", "chain_params", "mix", "ui_hierarchy"} {
		n += host.count("move_fx:2:fx3:" + k)
	}
	if n != 0 {
		t.Fatalf("an unopened Move-track block cost %d reads", n)
	}
}

func TestExtrasComponentOf(t *testing.T) {
	for key, want := range map[string]string{
		"fx1:time":              "fx1",
		"synth:cut":             "synth",
		"move_fx:2:fx3:time":    "move_fx:2:fx3",
		"move_fx:4:fx1:a:b":     "move_fx:4:fx1",
		"master_fx:fx1:time":    "master_fx:fx1",
		"master_fx:fx4:a:b":     "master_fx:fx4",
		"move_fx:2:volume":      "",
		"move_fx:5:fx1:time":    "",
		"move_fx:2:fx3":         "",
		"move_fx:2:fx3:":        "",
		"master_fx:fx5:time":    "",
		"master_fx:fx1":         "",
		"master_fx:volume":      "",
		"chain:1:volume":        "",
		"overtake_dsp:rui_poll": "",
	} {
		got, ok := extrasComponentOf(key)
		if got != want || ok != (want != "") {
			t.Errorf("extrasComponentOf(%q) = %q, %v; want %q", key, got, ok, want)
		}
	}
}
