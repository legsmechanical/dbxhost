package main

import "strings"

// browserWriteRefusal says why a parameter write that arrived over the Remote
// UI socket must not reach the host, or "" when it may.
//
// The socket's writes go to the host's one SET dispatcher, the same one the
// device UI uses, so every key the host accepts is reachable from a browser
// unless it is refused here. Most keys are a value for a module to interpret.
// A few make the HOST load code or open a file by the name it is handed:
//
//   - "<anything>:module" — every chain, Master FX, send FX and Move FX
//     position (synth, fx1..fx4, midi_fx*, master_fx[:fxN], send_fx:a|b:fxN,
//     move_fx:N:fxN). A bus position's value is a full path to a .so that the
//     host dlopen()s; a chain position's is a module id the chain resolves.
//   - "load_file" (slot) — reads a patch file at the path given and loads the
//     modules it names.
//   - "overtake_dsp:load" — dlopen()s the path given as the running tool's DSP.
//   - "overtake_dsp:" keys whose value is a file path the running tool's DSP
//     reads or writes: state_path, state_load, offline_load, export_take,
//     export_take_live.
//
// Nothing the manager's own pages or a module's web UI sends is among these —
// loading modules and choosing files happen on the device — so the refusal
// costs a legitimate page nothing, while a write from anything else that
// reaches the socket can no longer run code or touch a file of its choosing.
// The host checks its loaders' paths too (src/host/module_path_guard.h); this
// is the first of two locks, not the only one.
//
// A key carrying a control character is refused outright: the host reads keys
// as C strings, so "master_fx:fx1:module\x00x" would arrive as the loader key
// while looking like something else here.
func browserWriteRefusal(key string) string {
	for i := 0; i < len(key); i++ {
		if key[i] < 0x20 || key[i] == 0x7f {
			return "control character in key"
		}
	}
	last := key
	if i := strings.LastIndexByte(key, ':'); i >= 0 {
		last = key[i+1:]
	}
	switch last {
	case "module":
		return "loading a module is done on the device"
	case "load_file":
		return "loading a file is done on the device"
	}
	if sub, ok := strings.CutPrefix(key, overtakeParamPrefix); ok {
		switch sub {
		case "load":
			return "loading a module is done on the device"
		case "state_path", "state_load", "offline_load", "export_take", "export_take_live":
			return "this key names a file, which is chosen on the device"
		}
	}
	return ""
}
