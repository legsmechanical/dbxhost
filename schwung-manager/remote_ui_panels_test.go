// A module's own web panel, wherever the module is loaded: an instrument, an
// audio or MIDI FX at any of the four FX positions, a Move track's insert
// block, the master bus. Each test drives a real WebSocket against the host's
// side of the param channel (fakeHost, component_reads_test.go) and asks what
// the browser is told.

package main

import (
	"context"
	"encoding/json"
	"io"
	"log/slog"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"nhooyr.io/websocket"
	"nhooyr.io/websocket/wsjson"
)

// panelModule installs a module under modules/<cat>/<id>, with a web_ui.html
// when panel is true.
func panelModule(t *testing.T, base, cat, id, name string, panel bool) {
	t.Helper()
	dir := filepath.Join(base, "modules", cat, id)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		t.Fatal(err)
	}
	mj := `{"id":"` + id + `","name":"` + name + `"}`
	if err := os.WriteFile(filepath.Join(dir, "module.json"), []byte(mj), 0o644); err != nil {
		t.Fatal(err)
	}
	if panel {
		if err := os.WriteFile(filepath.Join(dir, "web_ui.html"), []byte("<html></html>"), 0o644); err != nil {
			t.Fatal(err)
		}
	}
}

func dialPanels(t *testing.T, ctx context.Context, host *fakeHost, base string) (*RemoteUI, *websocket.Conn, func()) {
	t.Helper()
	shm := &ShmParams{data: make([]byte, shmParamSize)}
	hctx, hcancel := context.WithCancel(ctx)
	go host.serve(hctx, shm)
	ru := NewRemoteUI(shm, nil, base, slog.New(slog.NewTextHandler(io.Discard, nil)))
	srv := httptest.NewServer(ru)
	conn, _, err := websocket.Dial(ctx, "ws"+strings.TrimPrefix(srv.URL, "http"), nil)
	if err != nil {
		t.Fatal(err)
	}
	conn.SetReadLimit(1 << 22)
	return ru, conn, func() { conn.Close(websocket.StatusNormalClosure, ""); srv.Close(); hcancel() }
}

type panelMsg struct {
	Type      string            `json:"type"`
	Slot      int               `json:"slot"`
	Component string            `json:"component"`
	URL       string            `json:"url"`
	Module    string            `json:"module"`
	Name      string            `json:"name"`
	Params    map[string]string `json:"params"`
	Data      json.RawMessage   `json:"data"`
}

// collect reads every message for d.
func collect(ctx context.Context, conn *websocket.Conn, d time.Duration) []panelMsg {
	var out []panelMsg
	rctx, cancel := context.WithTimeout(ctx, d)
	defer cancel()
	for {
		var m panelMsg
		if err := wsjson.Read(rctx, conn, &m); err != nil {
			return out
		}
		out = append(out, m)
	}
}

func customUIs(msgs []panelMsg) map[string]string {
	got := map[string]string{}
	for _, m := range msgs {
		if m.Type == "custom_ui" {
			got[m.Component] = m.URL
		}
	}
	return got
}

// A slot with a panel in every place one can be: the instrument, the MIDI FX,
// and FX 1 and FX 4 (this host's four blocks — FX 3/4 are the easy ones to
// miss). FX 2 holds a module with no panel.
func panelSlotHost() *fakeHost {
	return &fakeHost{asked: map[string]int{}, answers: map[string]string{
		"synth_module": "inst", "midi_fx1_module": "arp", "fx1_module": "eq",
		"fx2_module": "plain", "fx3_module": "", "fx4_module": "verb",
	}}
}

func panelSlotBase(t *testing.T) string {
	base := t.TempDir()
	panelModule(t, base, "sound_generators", "inst", "Inst", true)
	panelModule(t, base, "midi_fx", "arp", "Arp", true)
	panelModule(t, base, "audio_fx", "eq", "EQ", true)
	panelModule(t, base, "audio_fx", "plain", "Plain", false)
	panelModule(t, base, "audio_fx", "verb", "Verb", true)
	return base
}

func wantPanels(t *testing.T, got map[string]string) {
	t.Helper()
	want := map[string]string{
		"synth":    "/api/remote-ui/module-assets/inst/web_ui.html",
		"midi_fx1": "/api/remote-ui/module-assets/arp/web_ui.html",
		"fx1":      "/api/remote-ui/module-assets/eq/web_ui.html",
		"fx4":      "/api/remote-ui/module-assets/verb/web_ui.html",
	}
	for comp, url := range want {
		if got[comp] != url {
			t.Errorf("custom_ui for %s = %q, want %q", comp, got[comp], url)
		}
	}
	for comp := range got {
		if _, ok := want[comp]; !ok {
			t.Errorf("custom_ui sent for %s, which has no panel", comp)
		}
	}
}

// Every component's panel is offered, on each path that describes a whole
// slot: the subscribe, the slot-wide get_hierarchy, and the poller noticing a
// module change.
func TestPanelForEveryChainComponent(t *testing.T) {
	for _, req := range []map[string]any{
		{"type": "subscribe", "slot": 2},
		{"type": "get_hierarchy", "slot": 2},
	} {
		t.Run(req["type"].(string), func(t *testing.T) {
			t.Parallel()
			ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
			defer cancel()
			_, conn, done := dialPanels(t, ctx, panelSlotHost(), panelSlotBase(t))
			defer done()
			if err := wsjson.Write(ctx, conn, req); err != nil {
				t.Fatal(err)
			}
			wantPanels(t, customUIs(collect(ctx, conn, 1500*time.Millisecond)))
		})
	}
	t.Run("poll", func(t *testing.T) {
		t.Parallel()
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		ru, conn, done := dialPanels(t, ctx, panelSlotHost(), panelSlotBase(t))
		defer done()
		if err := wsjson.Write(ctx, conn, map[string]any{"type": "listen_slot", "slot": 2}); err != nil {
			t.Fatal(err)
		}
		time.Sleep(100 * time.Millisecond)
		ru.pollSlot(ctx, 2, &slotCache{params: map[string]string{}, hierarchies: map[string]string{}, modules: map[string]string{}})
		wantPanels(t, customUIs(collect(ctx, conn, 1500*time.Millisecond)))
	})
}

// The master bus loads by dsp PATH and answers with it; the panel is found by
// the directory the dsp lives in, on the subscribe and on the poller.
func TestPanelForMasterFx(t *testing.T) {
	host := func() *fakeHost {
		return &fakeHost{asked: map[string]int{}, answers: map[string]string{
			"master_fx:fx1:module": "/data/UserData/schwung/modules/audio_fx/eq/eq.so",
			"master_fx:fx2:module": "",
			"master_fx:fx3:module": "/data/UserData/schwung/modules/audio_fx/plain/plain.so",
			"master_fx:fx4:module": "/data/UserData/schwung/modules/audio_fx/verb/verb.so",
		}}
	}
	want := map[string]string{
		"master_fx:fx1": "/api/remote-ui/module-assets/eq/web_ui.html",
		"master_fx:fx4": "/api/remote-ui/module-assets/verb/web_ui.html",
	}
	check := func(t *testing.T, got map[string]string) {
		t.Helper()
		if len(got) != len(want) {
			t.Errorf("custom_ui = %v, want %v", got, want)
		}
		for comp, url := range want {
			if got[comp] != url {
				t.Errorf("custom_ui for %s = %q, want %q", comp, got[comp], url)
			}
		}
	}
	t.Run("subscribe", func(t *testing.T) {
		t.Parallel()
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		_, conn, done := dialPanels(t, ctx, host(), panelSlotBase(t))
		defer done()
		if err := wsjson.Write(ctx, conn, map[string]any{"type": "subscribe_master_fx"}); err != nil {
			t.Fatal(err)
		}
		check(t, customUIs(collect(ctx, conn, 1500*time.Millisecond)))
	})
	t.Run("poll", func(t *testing.T) {
		t.Parallel()
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		ru, conn, done := dialPanels(t, ctx, host(), panelSlotBase(t))
		defer done()
		if err := wsjson.Write(ctx, conn, map[string]any{"type": "subscribe_master_fx"}); err != nil {
			t.Fatal(err)
		}
		// Not read meanwhile: a read that times out closes the socket. The
		// subscribe offers each panel once, so the poller's offer is the
		// second.
		time.Sleep(800 * time.Millisecond)
		ru.pollMasterFx(ctx, &slotCache{params: map[string]string{}, hierarchies: map[string]string{}, modules: map[string]string{}})
		n := map[string]int{}
		for _, m := range collect(ctx, conn, 1500*time.Millisecond) {
			if m.Type == "custom_ui" {
				n[m.Component]++
			}
		}
		if n["master_fx:fx1"] != 2 || n["master_fx:fx4"] != 2 || len(n) != 2 {
			t.Errorf("custom_ui offers per position = %v, want fx1 and fx4 twice (subscribe, then the poller)", n)
		}
	})
}

// A Move track's insert block: the Sound view asks for it by component, and
// must be told which module is there (its card's name, and how it finds the
// module's panel). The panel itself then subscribes to that one component and
// gets that component's metadata and values — not the first track's.
func TestPanelForMoveTrackInsert(t *testing.T) {
	const comp = "move_fx:2:fx3"
	host := func() *fakeHost {
		return &fakeHost{asked: map[string]int{}, answers: map[string]string{
			comp + ":module":       "/data/UserData/schwung/modules/audio_fx/eq/eq.so",
			comp + ":ui_hierarchy": `{"levels":{"root":{"params":["gain"]}}}`,
			comp + ":chain_params": `[{"key":"gain","name":"Gain","type":"float"}]`,
			comp + ":gain":         "0.5",
			"synth_module":         "inst",
			"synth:ui_hierarchy":   `{"levels":{"root":{"params":["cut"]}}}`,
			"synth:chain_params":   `[{"key":"cut","name":"Cut","type":"float"}]`,
			"synth:cut":            "0.1",
		}}
	}
	t.Run("get_hierarchy names the module", func(t *testing.T) {
		t.Parallel()
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		_, conn, done := dialPanels(t, ctx, host(), panelSlotBase(t))
		defer done()
		if err := wsjson.Write(ctx, conn, map[string]any{"type": "get_hierarchy", "slot": 0, "component": comp}); err != nil {
			t.Fatal(err)
		}
		var h *panelMsg
		for _, m := range collect(ctx, conn, 1000*time.Millisecond) {
			if m.Type == "hierarchy" && m.Component == comp {
				m := m
				h = &m
			}
		}
		if h == nil {
			t.Fatal("no hierarchy for the insert block")
		}
		if h.Module != "eq" || h.Name != "EQ" {
			t.Errorf("hierarchy module/name = %q/%q, want eq/EQ", h.Module, h.Name)
		}
	})
	t.Run("the panel's subscribe is served as that component", func(t *testing.T) {
		t.Parallel()
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		_, conn, done := dialPanels(t, ctx, host(), panelSlotBase(t))
		defer done()
		if err := wsjson.Write(ctx, conn, map[string]any{"type": "subscribe", "slot": 0, "component": comp}); err != nil {
			t.Fatal(err)
		}
		var hier, params bool
		vals := map[string]string{}
		for _, m := range collect(ctx, conn, 1500*time.Millisecond) {
			switch m.Type {
			case "hierarchy":
				if m.Component == comp {
					hier = true
				} else {
					t.Errorf("hierarchy for %q sent to the %s panel", m.Component, comp)
				}
			case "chain_params":
				if m.Component == comp {
					params = true
				}
			case "param_update":
				for k, v := range m.Params {
					vals[k] = v
				}
			}
		}
		if !hier || !params {
			t.Errorf("the panel got hierarchy=%v chain_params=%v for its own component", hier, params)
		}
		if vals[comp+":gain"] != "0.5" {
			t.Errorf("the panel's value %s:gain = %q, want 0.5 (all: %v)", comp, vals[comp+":gain"], vals)
		}
		if _, ok := vals["synth:cut"]; ok {
			t.Error("the panel was sent the instrument's values")
		}
	})
}

func TestBusInsertComponent(t *testing.T) {
	for comp, want := range map[string]bool{
		"move_fx:1:fx1": true, "move_fx:4:fx4": true, "master_fx:fx1": true, "master_fx:fx4": true,
		"move_fx:5:fx1": false, "move_fx:1:fx5": false, "move_fx:1:volume": false, "move_fx:1:fx1:gain": false,
		"master_fx:fx0": false, "master_fx:lfo1": false, "fx1": false, "synth": false, "": false,
	} {
		if got := isBusInsertComponent(comp); got != want {
			t.Errorf("isBusInsertComponent(%q) = %v, want %v", comp, got, want)
		}
	}
}

// A write that makes the module move OTHER params (a macro): the moved values
// reach the page shortly after, in one re-read however many writes the gesture
// was.
func TestWriteRereadsTheComponent(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := &fakeHost{asked: map[string]int{}, takeSets: true, answers: map[string]string{
		"fx1_module":         "echo",
		"fx1:ui_hierarchy":   `{"levels":{"root":{"params":["time","rate"]}}}`,
		"fx1:chain_params":   `[{"key":"time","name":"Time","type":"float"},{"key":"rate","name":"Rate","type":"float"}]`,
		"fx1:time":           "0.1",
		"fx1:rate":           "10",
	}, onSet: func(h *fakeHost, key, val string) {
		if key == "fx1:time" { // TIME drives the repeat rate
			h.answers["fx1:rate"] = "rate-for-" + val
		}
	}}
	_, conn, done := dialPanels(t, ctx, host, t.TempDir())
	defer done()
	if err := wsjson.Write(ctx, conn, map[string]any{"type": "listen_slot", "slot": 3}); err != nil {
		t.Fatal(err)
	}
	time.Sleep(100 * time.Millisecond)
	before := host.count("fx1:rate")
	for _, v := range []string{"0.2", "0.3", "0.4"} { // one drag
		if err := wsjson.Write(ctx, conn, map[string]any{"type": "set_param", "slot": 3, "key": "fx1:time", "value": v}); err != nil {
			t.Fatal(err)
		}
		time.Sleep(40 * time.Millisecond)
	}
	got := values(ctx, t, conn, 1200*time.Millisecond)
	if got["fx1:rate"] != "rate-for-0.4" {
		t.Errorf("the moved param reached the page as %q, want rate-for-0.4 (all: %v)", got["fx1:rate"], got)
	}
	if n := host.count("fx1:rate") - before; n != 1 {
		t.Errorf("fx1:rate was read %d times after a three-write gesture, want 1", n)
	}
}

// A write to something that is not a chain component (a Move track's insert,
// say) re-reads nothing: the channel the device UI uses is left alone.
func TestWriteOutsideTheChainRereadsNothing(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	host := &fakeHost{asked: map[string]int{}, takeSets: true, answers: map[string]string{
		"fx1_module": "echo", "fx1:chain_params": `[{"key":"rate","type":"float"}]`, "fx1:rate": "1",
	}}
	_, conn, done := dialPanels(t, ctx, host, t.TempDir())
	defer done()
	if err := wsjson.Write(ctx, conn, map[string]any{"type": "listen_slot", "slot": 0}); err != nil {
		t.Fatal(err)
	}
	time.Sleep(100 * time.Millisecond)
	reads := func() int {
		host.mu.Lock()
		defer host.mu.Unlock()
		n := 0
		for _, c := range host.asked {
			n += c
		}
		return n
	}
	before := reads()
	if err := wsjson.Write(ctx, conn, map[string]any{"type": "set_param", "slot": 0, "key": "move_fx:1:fx1:gain", "value": "0.5"}); err != nil {
		t.Fatal(err)
	}
	collect(ctx, conn, 800*time.Millisecond)
	if n := reads() - before; n != 0 {
		host.mu.Lock()
		t.Errorf("a write outside the chain was followed by %d reads: %v", n, host.asked)
		host.mu.Unlock()
	}
}
