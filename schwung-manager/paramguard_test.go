package main

import (
	"bytes"
	"context"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"nhooyr.io/websocket"
	"nhooyr.io/websocket/wsjson"
)

// Keys that make the host load code or open a file by the name it is handed
// are refused; each refusal has a near miss beside it that must pass, so a
// guard that refused too much fails here as well.
func TestBrowserWriteRefusal(t *testing.T) {
	refused := []string{
		"synth:module", "fx1:module", "fx2:module", "fx3:module", "fx4:module",
		"midi_fx1:module", "midi_fx2:module",
		"module", "master_fx:module", "master_fx:fx1:module", "fx4:module",
		"send_fx:a:fx1:module", "send_fx:b:fx2:module",
		"move_fx:1:fx1:module", "move_fx:4:fx4:module",
		"load_file", "slot:load_file",
		"overtake_dsp:load",
		"overtake_dsp:state_path", "overtake_dsp:state_load", "overtake_dsp:offline_load",
		"overtake_dsp:export_take", "overtake_dsp:export_take_live",
		// the host reads keys as C strings: everything after a NUL is gone
		"master_fx:fx1:module\x00x", "synth:module\x00", "fx1:cutoff\x00", "fx1:\ncutoff",
	}
	for _, k := range refused {
		if browserWriteRefusal(k) == "" {
			t.Errorf("%q: allowed, want refused", k)
		}
	}
	allowed := []string{
		"synth:cutoff", "fx1:mix", "master_fx:fx1:mix", "send_fx:a:fx1:time",
		"move_fx:1:fx2:drive", "chain:3:vol",
		"synth:module_mode", "synth:modules", "fx1:sub_module", "synth:load",
		"synth:preset", "synth:preset_index", "synth:sample_path",
		"overtake_dsp:transport", "overtake_dsp:bpm", "overtake_dsp:ui_ask",
		"overtake_dsp:t3_c2_l0_note_add", "overtake_dsp:unload_ok",
		"overtake_dsp:state_loaded", "overtake_dsp:loaded", "overtake_dsp:t1_module",
	}
	for _, k := range allowed {
		if r := browserWriteRefusal(k); r != "" {
			t.Errorf("%q: refused (%s), want allowed", k, r)
		}
	}
}

// Through the socket: both write messages refuse a loader key with an error
// and never touch the mailbox, while an ordinary key still lands.
func TestRemoteUIRefusesLoaderWrites(t *testing.T) {
	shm := &ShmParams{data: make([]byte, shmParamSize)}
	ru := NewRemoteUI(shm, nil, t.TempDir(), slog.New(slog.NewTextHandler(io.Discard, nil)))
	srv := httptest.NewServer(ru)
	defer srv.Close()

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	conn, _, err := websocket.Dial(ctx, "ws"+strings.TrimPrefix(srv.URL, "http"), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close(websocket.StatusNormalClosure, "")

	inMailbox := func(s string) bool {
		shm.mu.Lock()
		defer shm.mu.Unlock()
		return bytes.Contains(shm.data, []byte(s))
	}
	readError := func(what string) string {
		t.Helper()
		for {
			var m map[string]any
			if err := wsjson.Read(ctx, conn, &m); err != nil {
				t.Fatalf("%s: no reply: %v", what, err)
			}
			if m["type"] == "error" {
				msg, _ := m["message"].(string)
				return msg
			}
		}
	}

	slot := 0
	for _, m := range []map[string]any{
		{"type": "set_param", "slot": slot, "key": "synth:module", "value": "../../../tmp/x"},
		{"type": "set_master_fx_param", "key": "master_fx:fx1:module", "value": "/tmp/evil.so"},
		{"type": "set_param", "slot": slot, "key": "overtake_dsp:load", "value": "/tmp/evil.so"},
	} {
		if err := wsjson.Write(ctx, conn, m); err != nil {
			t.Fatal(err)
		}
		key := m["key"].(string)
		if msg := readError(key); !strings.Contains(msg, "refused") {
			t.Errorf("%s: error %q, want a refusal", key, msg)
		}
		if inMailbox(key) {
			t.Errorf("%s: reached the mailbox", key)
		}
	}

	// control: an ordinary write still goes through
	if err := wsjson.Write(ctx, conn, map[string]any{"type": "set_param", "slot": slot, "key": "synth:cutoff", "value": "0.5"}); err != nil {
		t.Fatal(err)
	}
	deadline := time.Now().Add(5 * time.Second)
	for !inMailbox("synth:cutoff") && time.Now().Before(deadline) {
		time.Sleep(10 * time.Millisecond)
	}
	if !inMailbox("synth:cutoff") {
		t.Error("an ordinary set_param never reached the mailbox")
	}
}

// A page on another site may not open the socket at all; the manager's own
// pages, and clients that are not browsers (no Origin), may.
func TestRemoteUISocketRefusesForeignOrigins(t *testing.T) {
	shm := &ShmParams{data: make([]byte, shmParamSize)}
	ru := NewRemoteUI(shm, nil, t.TempDir(), slog.New(slog.NewTextHandler(io.Discard, nil)))
	srv := httptest.NewServer(ru)
	defer srv.Close()
	url := "ws" + strings.TrimPrefix(srv.URL, "http")
	host := strings.TrimPrefix(srv.URL, "http://")

	dial := func(origin string) error {
		ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer cancel()
		h := http.Header{}
		if origin != "" {
			h.Set("Origin", origin)
		}
		conn, _, err := websocket.Dial(ctx, url, &websocket.DialOptions{HTTPHeader: h})
		if err == nil {
			conn.Close(websocket.StatusNormalClosure, "")
		}
		return err
	}
	for _, o := range []string{"", "http://" + host} {
		if err := dial(o); err != nil {
			t.Errorf("Origin %q: refused (%v), want admitted", o, err)
		}
	}
	for _, o := range []string{"https://evil.example", "http://evil.example:" + strings.Split(host, ":")[1], "null"} {
		if err := dial(o); err == nil {
			t.Errorf("Origin %q: admitted, want refused", o)
		}
	}
}
