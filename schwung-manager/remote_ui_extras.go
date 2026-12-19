package main

// The viz.extra_keys pump: values a module's widgets NAME but that own no cell.
//
// A widget may name a value that owns no cell of its own — `viz.extra_keys` on
// a chain param, or `extra_keys` on an `as_page` canvas param (see
// docs/PARAM_PAGES.md). The device's knob grid has always read these; without
// this the Remote UI never did, so a module whose web panel draws from one
// went BLIND in the browser while working perfectly on the device — with
// nothing to say why, because an unfetched key is indistinguishable from an
// empty one.
//
// Three paths carry them, all as ordinary param_update messages keyed
// "<component>:<key>":
//   - with every initial value send (sendInitialParamValues,
//     broadcastInitialParamValues);
//   - when any of the component's params changes (notifyLoop), throttled —
//     an extra key is DERIVED, so no write ever names it;
//   - on a slow heartbeat, for what no write announces (the transport, a
//     worker thread finishing).
// Only values that moved are re-sent, and nothing is read while no page is
// subscribed to the slot.

import (
	"context"
	"encoding/json"
	"fmt"
	"strings"
	"time"
)

// chainParam is the part of a chain_params entry the manager reads.
type chainParam struct {
	Key string `json:"key"`
	// A widget's extra keys live under viz (viz.extra_keys / viz.extraKeys).
	Viz vizDecl `json:"viz"`
	// An `as_page` canvas param declares its extras on the param itself, not
	// under viz (page_plan.mjs declaredCanvasExtraKeys). Same cap, same reads.
	ExtraKeys      []string `json:"extra_keys"`
	ExtraKeysCamel []string `json:"extraKeys"`
	// "live": true — the device re-reads the key as <key>:effective every tick
	// (page_controller.mjs liveExtraKeys). For a key that is ALSO a widget's
	// extra key, the pump carries it like an extra (see extrasOf).
	Live looseTrue `json:"live"`
}

// vizDecl is the part of a param's `viz` the manager reads. `viz` is NOT
// always an object: `"viz": false` turns a cell's widget off, and as a plain
// struct field that one bool would fail json.Unmarshal for the WHOLE array —
// the component would read as declaring nothing, and the Remote UI would fetch
// no values. Anything but an object is "no extras", never an error.
type vizDecl struct {
	ExtraKeys      []string `json:"extra_keys"`
	ExtraKeysCamel []string `json:"extraKeys"`
}

func (v *vizDecl) UnmarshalJSON(b []byte) error {
	type plain vizDecl
	var p plain
	if json.Unmarshal(b, &p) != nil {
		*v = vizDecl{}
		return nil
	}
	*v = vizDecl(p)
	return nil
}

// looseTrue is true only for the JSON literal true — the device's
// `m.live === true` — and never fails the entry it sits in.
type looseTrue bool

func (t *looseTrue) UnmarshalJSON(b []byte) error {
	*t = looseTrue(string(b) == "true")
	return nil
}

// maxDeclaredExtraKeys is viz.mjs's MAX_DECLARED_EXTRA_KEYS, applied per
// declaration exactly as the device applies it: the first four distinct names,
// and the rest are ignored. The device cap is what bounds the read budget; a
// browser reading more than the device would make an over-declared module cost
// more here than on the hardware. remote_ui_extras_test.go pins the two values
// together.
const maxDeclaredExtraKeys = 4

// maxRemoteExtraKeys bounds the union across a whole component. The device
// only reads the extras of the page on screen; this path reads every page's
// at once, twice a second, so it needs a ceiling of its own.
const maxRemoteExtraKeys = 16

// capExtraKeys is the device's declaredExtraKeys/declaredCanvasExtraKeys:
// distinct, non-empty, first four.
func capExtraKeys(raw []string) []string {
	var out []string
	for _, k := range raw {
		if k == "" || containsString(out, k) {
			continue
		}
		out = append(out, k)
		if len(out) >= maxDeclaredExtraKeys {
			break
		}
	}
	return out
}

func containsString(list []string, s string) bool {
	for _, v := range list {
		if v == s {
			return true
		}
	}
	return false
}

// declaredExtraKeys returns what one param declares — its widget's list, then
// its canvas list — preferring the snake_case spelling when present, as the
// device does (`v.extra_keys || v.extraKeys`).
func (p chainParam) declaredExtraKeys() (widget, canvas []string) {
	pick := func(snake, camel []string) []string {
		if snake != nil {
			return snake
		}
		return camel
	}
	return capExtraKeys(pick(p.Viz.ExtraKeys, p.Viz.ExtraKeysCamel)),
		capExtraKeys(pick(p.ExtraKeys, p.ExtraKeysCamel))
}

// extrasOf collects the distinct extra keys named across a component's
// chain_params, in declaration order, capped at maxRemoteExtraKeys.
//
// A key that has a chain_params entry of its own is left out — the main loop
// fetches those — UNLESS that entry is `"live": true` and a widget names it in
// viz.extra_keys. That is the device's live extra key ("An extra key may be
// live", docs/MODULES.md): the module moves it itself, so no write announces
// it and only the pump can carry it. Like the device, live applies to a
// widget's list, not a canvas page's own. Those keys are also in live, and are
// read as <key>:effective with the plain key as the fallback.
func extrasOf(params []chainParam) (keys []string, live map[string]bool) {
	declared := make(map[string]bool, len(params))
	isLive := make(map[string]bool)
	for _, p := range params {
		if p.Key != "" {
			declared[p.Key] = true
			if p.Live {
				isLive[p.Key] = true
			}
		}
	}
	seen := make(map[string]bool)
	add := func(k string, liveKey bool) bool {
		if seen[k] {
			return true
		}
		if len(keys) >= maxRemoteExtraKeys {
			return false
		}
		seen[k] = true
		keys = append(keys, k)
		if liveKey {
			if live == nil {
				live = make(map[string]bool)
			}
			live[k] = true
		}
		return true
	}
	for _, p := range params {
		widget, canvas := p.declaredExtraKeys()
		for _, k := range widget {
			if declared[k] && !isLive[k] {
				continue
			}
			if !add(k, declared[k]) {
				return keys, live
			}
		}
		for _, k := range canvas {
			if declared[k] {
				continue
			}
			if !add(k, false) {
				return keys, live
			}
		}
	}
	return keys, live
}

// extraKeysOf is extrasOf's key list.
func extraKeysOf(params []chainParam) []string {
	keys, _ := extrasOf(params)
	return keys
}

// readChainParams reads and parses a component's chain_params, and says
// whether the answer is DEFINITIVE — the read completed and parsed to a
// declaration. A failed read, an empty answer (a module still loading serves
// "") and a truncated document all return false: none of them is news about
// what the module declares.
func (ru *RemoteUI) readChainParams(slot uint8, comp string) ([]chainParam, bool) {
	shm := ru.ensureShm()
	if shm == nil {
		return nil, false
	}
	raw, err := shm.GetParam(slot, comp+":chain_params")
	return parseChainParams(raw, err)
}

func parseChainParams(raw string, err error) ([]chainParam, bool) {
	if err != nil || raw == "" {
		return nil, false
	}
	// Parse the array, then each entry on its own: one entry the struct cannot
	// hold must cost that entry, not the declaration. A document that is not an
	// array at all (truncated at the buffer cap) is still not an answer.
	var entries []json.RawMessage
	if json.Unmarshal([]byte(raw), &entries) != nil {
		return nil, false
	}
	params := make([]chainParam, 0, len(entries))
	for _, e := range entries {
		var p chainParam
		if json.Unmarshal(e, &p) != nil {
			continue
		}
		params = append(params, p)
	}
	return params, true
}

// readExtra reads one extra key. A live one is asked for as <key>:effective
// first: its plain key answers with the BASE, and the driven value is the
// point. "" there is an unserved key, not a value — fall back to the plain
// key, as the device does.
func (ru *RemoteUI) readExtra(shm *ShmParams, slot uint8, comp, key string, live bool) (string, bool) {
	fullKey := comp + ":" + key
	if live {
		if v, err := shm.GetParam(slot, fullKey+":effective"); err == nil && v != "" {
			return v, true
		}
	}
	v, err := shm.GetParam(slot, fullKey)
	if err != nil {
		return "", false
	}
	return v, true
}

// fetchExtraKeysFrom reads the values of the extra keys named by a
// component's chain_params, for an initial value send. skip names full keys
// the caller already sent (a "state" snapshot): a plain extra among them is
// not read again; a live one still is, since the snapshot holds its base.
func (ru *RemoteUI) fetchExtraKeysFrom(slot uint8, comp string, params []chainParam, skip map[string]bool) map[string]string {
	keys, live := extrasOf(params)
	if len(keys) == 0 {
		return nil
	}
	shm := ru.ensureShm()
	if shm == nil {
		return nil
	}
	out := make(map[string]string, len(keys))
	for _, k := range keys {
		fullKey := comp + ":" + k
		if skip[fullKey] && !live[k] {
			continue
		}
		if v, ok := ru.readExtra(shm, slot, comp, k, live[k]); ok {
			out[fullKey] = v
		}
	}
	return out
}

// extrasRefreshThrottle bounds how often a component's extra keys are re-read
// because one of its params CHANGED. A jog spin is a stream of writes; this
// makes it ~6 reads a second rather than one per detent, and the device UI is
// using the same channel.
const extrasRefreshThrottle = 150 * time.Millisecond

// extrasDecl is one cached answer to "which extra keys does this declare".
type extrasDecl struct {
	keys       []string
	live       map[string]bool
	definitive bool
	at         time.Time
}

// extrasRetryInterval is how long a NON-definitive declaration is believed.
const extrasRetryInterval = 5 * time.Second

func (e extrasDecl) fresh(now time.Time) bool {
	return e.definitive || now.Sub(e.at) < extrasRetryInterval
}

// declaredExtras answers "what does this component publish that has no cell
// of its own", from a per-component cache.
//
// The list is a property of the loaded MODULE, not of its state, so re-reading
// chain_params for it on every change would double the cost of the one thing
// this path exists to keep cheap. invalidateExtraKeys drops the entry when the
// slot poller sees the component's module change, the only event that can make
// a DEFINITIVE answer wrong.
//
// A non-definitive answer — the read timed out, or the module is still loading
// and serves "" — is cached only for extrasRetryInterval. Caching it like the
// real thing would turn one busy frame into "this module declares nothing"
// until the module was swapped, and the poller's invalidation runs exactly
// when a loading module cannot answer yet.
func (ru *RemoteUI) declaredExtras(slot uint8, comp string) extrasDecl {
	k := fmt.Sprintf("%d|%s", slot, comp)
	now := time.Now()

	ru.extrasMu.Lock()
	if e, ok := ru.extrasKeys[k]; ok && e.fresh(now) {
		ru.extrasMu.Unlock()
		return e
	}
	ru.extrasMu.Unlock()

	params, definitive := ru.readChainParams(slot, comp)
	keys, live := extrasOf(params)
	e := extrasDecl{keys: keys, live: live, definitive: definitive, at: now}

	ru.extrasMu.Lock()
	if ru.extrasKeys == nil {
		ru.extrasKeys = make(map[string]extrasDecl)
	}
	// Cache the empty answer too: most components declare no extra keys, and
	// re-asking them on every change is exactly the flood this avoids.
	ru.extrasKeys[k] = e
	ru.extrasMu.Unlock()
	return e
}

func (ru *RemoteUI) invalidateExtraKeys(slot uint8, comp string) {
	ru.extrasMu.Lock()
	defer ru.extrasMu.Unlock()
	delete(ru.extrasKeys, fmt.Sprintf("%d|%s", slot, comp))
	// The last-sent values belonged to the previous module.
	prefix := fmt.Sprintf("%d|%s:", slot, comp)
	for vk := range ru.extrasValue {
		if strings.HasPrefix(vk, prefix) {
			delete(ru.extrasValue, vk)
		}
	}
}

// pushExtraKeys re-reads a component's extra keys and sends the ones that
// moved to the given subscribers. The caller holds the gate (extrasGate);
// this releases it.
//
// WHY THE NOTIFY RING IS NOT ENOUGH ON ITS OWN. The ring carries the key that
// was WRITTEN. An extra key is DERIVED — computed from the edit that just
// landed, or by the module itself — so no write ever names it, and outside an
// initial value send it was never re-read.
func (ru *RemoteUI) pushExtraKeys(ctx context.Context, slot uint8, comp string, clients []*ruClient) {
	defer ru.extrasDone(slot, comp)
	if len(clients) == 0 {
		return
	}
	shm := ru.ensureShm()
	if shm == nil {
		return
	}
	d := ru.declaredExtras(slot, comp)
	if len(d.keys) == 0 {
		return
	}
	out := make(map[string]string, len(d.keys))
	for _, k := range d.keys {
		val, ok := ru.readExtra(shm, slot, comp, k, d.live[k])
		if !ok {
			continue
		}
		// Send only what MOVED: the heartbeat asks twice a second, and a value
		// that has not changed must not become 2 messages a second on the wire.
		fullKey := comp + ":" + k
		vk := fmt.Sprintf("%d|%s", slot, fullKey)
		ru.extrasMu.Lock()
		same := ru.extrasValue != nil && ru.extrasValue[vk] == val
		if !same {
			if ru.extrasValue == nil {
				ru.extrasValue = make(map[string]string)
			}
			ru.extrasValue[vk] = val
		}
		ru.extrasMu.Unlock()
		if !same {
			out[fullKey] = val
		}
	}
	if len(out) == 0 {
		return
	}
	update := wsParamUpdate{Type: "param_update", Slot: slot, Params: out}
	for _, c := range clients {
		ru.writeJSONTry(ctx, c, update)
	}
}

// extrasGate answers whether a push for this component may START now: not
// sooner than minInterval since the last one, and never while one is still in
// flight.
//
// The in-flight half matters: two overlapping pushes read the same keys and
// answer in whatever order the param channel serves them, so the browser could
// receive an OLDER value after a newer one — a playhead that jumps backwards,
// which reads as the module misbehaving rather than the manager racing itself.
func (ru *RemoteUI) extrasGate(slot uint8, comp string, minInterval time.Duration) bool {
	k := fmt.Sprintf("%d|%s", slot, comp)
	now := time.Now()

	ru.extrasMu.Lock()
	defer ru.extrasMu.Unlock()
	if ru.extrasBusy[k] {
		return false
	}
	if last, ok := ru.extrasLast[k]; ok && now.Sub(last) < minInterval {
		return false
	}
	if ru.extrasLast == nil {
		ru.extrasLast = make(map[string]time.Time)
	}
	if ru.extrasBusy == nil {
		ru.extrasBusy = make(map[string]bool)
	}
	ru.extrasLast[k] = now
	ru.extrasBusy[k] = true
	return true
}

func (ru *RemoteUI) extrasDone(slot uint8, comp string) {
	ru.extrasMu.Lock()
	defer ru.extrasMu.Unlock()
	delete(ru.extrasBusy, fmt.Sprintf("%d|%s", slot, comp))
}

// extrasHeartbeat is the SLOW ask, for the changes that no write announces.
//
// The change-driven push covers edits, because an edit is a param write. It
// cannot cover the TRANSPORT — press play and the module starts running with
// nothing written anywhere — nor anything a worker thread finishes.
//
// 500ms is ~2 reads per extra key a second on the shared param channel while a
// page is subscribed to a slot whose modules declare extra keys, and nothing at
// all otherwise. Only values that actually moved are sent.
const extrasHeartbeat = 500 * time.Millisecond

func (ru *RemoteUI) extrasHeartbeatLoop(ctx context.Context) {
	ticker := time.NewTicker(extrasHeartbeat)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}
		ru.extrasHeartbeatTick(ctx)
	}
}

func (ru *RemoteUI) extrasHeartbeatTick(ctx context.Context) {
	if ru.ensureShm() == nil {
		return
	}
	slots, _ := ru.activeSlotsAndMasterFx()
	for _, slot := range slots {
		subs := ru.subscribedClients(slot)
		if len(subs) == 0 {
			continue // nobody is looking: never touch the param channel
		}
		for _, comp := range ru.loadedSlotComps(slot) {
			if len(ru.declaredExtras(slot, comp).keys) == 0 {
				continue
			}
			if !ru.extrasGate(slot, comp, extrasHeartbeat) {
				continue
			}
			go ru.pushExtraKeys(ctx, slot, comp, subs)
		}
	}
	// The bus insert blocks: a Move track's effects and the Master FX, which
	// no chain slot's poll lists.
	for comp, subs := range ru.busInsertWatchers() {
		if len(ru.declaredExtras(0, comp).keys) == 0 {
			continue
		}
		if !ru.extrasGate(0, comp, extrasHeartbeat) {
			continue
		}
		go ru.pushExtraKeys(ctx, 0, comp, subs)
	}
}

// extrasComponentOf names the component a written key belongs to, when that
// component can declare extra keys: a chain position ("fx1:time" -> "fx1"), a
// Move track's insert block ("move_fx:2:fx3:time" -> "move_fx:2:fx3") or a
// Master FX position ("master_fx:fx1:time" -> "master_fx:fx1").
func extrasComponentOf(key string) (string, bool) {
	if i := strings.Index(key, ":"); i > 0 && isChainComponent(key[:i]) {
		return key[:i], true
	}
	segs := 0
	switch {
	case strings.HasPrefix(key, "move_fx:"):
		segs = 3
	case strings.HasPrefix(key, "master_fx:"):
		segs = 2
	default:
		return "", false
	}
	parts := strings.SplitN(key, ":", segs+1)
	if len(parts) != segs+1 || parts[segs] == "" {
		return "", false
	}
	comp := strings.Join(parts[:segs], ":")
	if !isBusInsertComponent(comp) {
		return "", false
	}
	return comp, true
}

// componentWatchers is who sees a component's values: a Master FX position's
// go to the Master FX subscribers, a Move track's insert block's to the pages
// open for that block, and a chain position's to the slot's subscribers.
func (ru *RemoteUI) componentWatchers(slot uint8, comp string) []*ruClient {
	switch {
	case strings.HasPrefix(comp, "master_fx:"):
		return ru.masterFxSubscribedClients()
	case strings.HasPrefix(comp, "move_fx:"):
		return ru.busInsertWatchers()[comp]
	}
	return ru.subscribedClients(slot)
}

// busInsertWatchers maps each bus insert block someone is looking at to the
// clients looking: the Move-track blocks a page subscribed to, and every loaded
// Master FX position while a page follows the Master FX.
func (ru *RemoteUI) busInsertWatchers() map[string][]*ruClient {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	out := make(map[string][]*ruClient)
	for c := range ru.clients {
		c.mu.Lock()
		if c.subs[0] {
			for comp := range c.busPanels {
				out[comp] = append(out[comp], c)
			}
		}
		if c.masterFxSub {
			for comp, loaded := range ru.masterFxLoaded {
				if loaded {
					out[comp] = append(out[comp], c)
				}
			}
		}
		c.mu.Unlock()
	}
	return out
}

func (ru *RemoteUI) setMasterFxLoaded(comp string, loaded bool) {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	if ru.masterFxLoaded == nil {
		ru.masterFxLoaded = make(map[string]bool)
	}
	ru.masterFxLoaded[comp] = loaded
}

// loadedSlotComps is the last poll's loaded components for a slot.
func (ru *RemoteUI) loadedSlotComps(slot uint8) []string {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	return append([]string(nil), ru.slotLoaded[slot]...)
}

// setSlotLoaded records a slot's loaded components (pollSlot).
func (ru *RemoteUI) setSlotLoaded(slot uint8, comps []string) {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	if ru.slotLoaded == nil {
		ru.slotLoaded = make(map[uint8][]string)
	}
	ru.slotLoaded[slot] = comps
}
