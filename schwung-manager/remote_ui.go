package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"nhooyr.io/websocket"
	"nhooyr.io/websocket/wsjson"
)

// ---------------------------------------------------------------------------
// RemoteUI — WebSocket bridge between browser clients and ShmParams
// ---------------------------------------------------------------------------

// RemoteUI manages WebSocket connections for the remote parameter UI.
// Each client can subscribe to one or more shadow chain slots; the poll
// loop fetches parameter values via ShmParams and pushes diffs.
//
// ShmParams may be nil at startup (shared memory not yet created) and will
// be lazily connected when the first request arrives.
type RemoteUI struct {
	shm        *ShmParams
	setRing    *ShmWebParamSetRing    // fast fire-and-forget param writes (~3ms)
	notifyRing *ShmWebParamNotifyRing // push-based param change notifications from shim
	basePath   string                 // e.g. /data/UserData/schwung — for locating module web_ui.html
	logger     *slog.Logger
	surface    *surfaceSink // the Screen view's gestures (shmsurface.go)

	mu      sync.Mutex
	clients map[*ruClient]struct{}
	// connected counts clients without ru.mu, for ShmParams' hold check
	// (which runs with no lock held and must not take ru.mu).
	connected atomic.Int32

	// fetches: the one-by-one value reads in flight, by "slot|comp". A second
	// page asking for the same component JOINS the read already running
	// rather than starting its own: two reads of one module's values at once
	// each lost a fifth of them to the busy channel (seen on the device,
	// Osirus 122 and 132 of 152, for its panel and its Sound card). Guarded
	// by fetchMu.
	fetchMu sync.Mutex
	fetches map[string]*paramFetch

	// toolPresent latches whether an overtake tool was active on the previous
	// tool-tick, so a transition to "no tool" fires exactly one tool_info(gone)
	// signal to Tool-tab clients. Guarded by mu.
	toolPresent bool
	// toolID caches the last successfully probed overtake tool id while
	// toolPresent — so a subscribe that races mailbox contention can still
	// seed the client instead of dead-ending it on "no tool".
	toolID string
	// toolGoneStreak counts consecutive confirmed-absent ticks; tool-gone is
	// only signaled once it reaches the debounce threshold (a single absent
	// answer can be a stomped-mailbox artifact, and a false gone dead-ends
	// the client's tool UI).
	toolGoneStreak int

	// moduleNames caches module id -> module.json display name (mixer badge).
	// Guarded by mu.
	moduleNames map[string]string

	// refetchMu guards refetchTimers: one debounce timer per "slot|component".
	// See scheduleComponentRefetch.
	refetchMu     sync.Mutex
	refetchTimers map[string]*time.Timer

	// toolKick delivers a shim-pushed "rui_poll" digest (notify ring, F4 push
	// path) to toolTickLoop so it services Tool-tab clients immediately instead
	// of waiting for the next poll tick. Buffered(1); a pending kick is replaced
	// by the newer digest.
	toolKick chan string
	// lastToolNotify is the UnixNano of the last shim rui_poll push. While
	// recent, the tool ticker relaxes to a slow backstop — the notify ring is
	// the primary update source. Guarded by mu.
	lastToolNotify time.Time
	// lastToolFull throttles full tool-state reads/fan-outs: rapid edit streams
	// (FX knob drags) bump the rev per set_param, and servicing every kick with
	// a 64KB read + full push melts the WiFi link. Guarded by mu.
	lastToolFull time.Time

	// extrasMu guards the viz.extra_keys pump's state, all keyed by
	// "slot|component": the declared key list (so a push costs one read per key
	// and not a chain_params read on top of them; invalidated when the slot
	// poller sees that component's module change), when it last pushed, whether
	// a push is in flight, and the last value sent for each key.
	extrasMu    sync.Mutex
	extrasKeys  map[string]extrasDecl
	extrasLast  map[string]time.Time
	extrasBusy  map[string]bool
	extrasValue map[string]string

	// slotLoaded is the last poll's loaded components per slot (guarded by
	// mu), so the extras heartbeat walks the positions that exist without a
	// read of its own. Written by pollSlot.
	slotLoaded map[uint8][]string
	// the Master FX positions ("master_fx:fxN") the last poll found a module
	// at; read by the extra keys' heartbeat
	masterFxLoaded map[string]bool
}

// ruClient represents a single WebSocket connection.
type ruClient struct {
	conn *websocket.Conn
	// mu guards client STATE (subs, tool cursors). It must never be held
	// across a network write — a wedged client would then stall every loop
	// that touches this client's state for up to the write timeout.
	mu sync.Mutex
	// writeMu serialises conn writes (wsjson.Write allows one writer at a
	// time). Kept separate from mu so a stalled write blocks only writers.
	writeMu sync.Mutex

	// when the connection was accepted — the close log says how long it held
	opened time.Time
	// gone ends when the connection does — read failure, handler exit, or a
	// failed write (which closes the socket). Long reads made FOR this client
	// (a subscribe's one-by-one param fetch) stop on it: a page that dropped
	// and reconnected otherwise left its old fetch running beside the new
	// one, and a few kept pages reconnecting stacked enough one-by-one reads
	// to starve the shared param channel (the editor stopped responding).
	gone     context.Context
	markGone context.CancelFunc

	// slots this client is subscribed to (slot index -> true)
	subs map[uint8]bool
	// what this page holds down on the surface, let go when it leaves
	held surfaceHeld
	// whether this page may drive the surface at all (surfaceOriginOK)
	surfaceOK bool
	// whether this client is subscribed to master FX
	masterFxSub bool
	// the Move-track insert blocks (move_fx:<n>:fx<k>, on position 0) this
	// client subscribed to one at a time: a module's panel for that block. The
	// extra keys' heartbeat asks these, and only while one is open.
	busPanels map[string]bool
	// whether this client is subscribed to the mixer surface (the 8 unified
	// positions in the chain:<n>:/move_fx:<n>: wire namespace — see mixerkeys.go)
	mixerSub bool
	// whether this client is subscribed to the active overtake tool's UI
	toolSub bool
	// rev-gated tool polling: skip the heavy "state" snapshot read unless the
	// tool's cheap "rui_poll" digest (rev:on:tick:bpm) shows a content change.
	// Touched only from this client's WS read goroutine. toolSynced=false until
	// the first full fetch.
	toolSynced   bool
	toolLastRev  int64
	toolLastTick int64
	// toolLastSnap: the last full snapshot this client ACKED (write returned
	// true), used to send per-client DELTAS instead of the whole ~64KB map on
	// every rev change. nil = next push must be full (fresh subscribe,
	// resubscribe, tool arrival — anything that resets toolSynced also nils
	// this). The stored map is never mutated after fetch, so sharing the
	// fetch's map across clients is safe.
	toolLastSnap map[string]string
	toolLastOn   bool      // last pushed play-state; start/stop EDGES must be pushed
	toolPlayAt   time.Time // last playhead push — rate-limited (edges exempt)
	// toolLastEditAt: when this client last sent an overtake CONTENT edit —
	// used to arm the quiet window only for edit STORMS (see handleSetParam).
	toolLastEditAt time.Time
	// toolQuietUntil: this client sent an overtake set_param recently, so it is
	// mid-edit. Skip snapshot pushes to it until the window passes — its UI is
	// optimistic and REJECTS echoes of its own edits anyway, and during a knob
	// drag those echoes (a 64KB read + ~150KB WS frame per rev bump) saturate
	// the WiFi link and stall everything for tens of seconds.
	toolQuietUntil time.Time
}

// per-slot cached state used by the poll loop.
type slotCache struct {
	params      map[string]string // key -> last known value
	hierarchies map[string]string // component -> last ui_hierarchy JSON
	modules     map[string]string // component -> last module ID
}

// --- Inbound message types (browser -> server) ---

type wsMessage struct {
	Type      string  `json:"type"`
	Slot      *uint8  `json:"slot,omitempty"`
	Key       string  `json:"key,omitempty"`
	Value     string  `json:"value,omitempty"`
	Component string  `json:"component,omitempty"` // get_hierarchy / subscribe: serve ONE component
	Pkts      [][]int `json:"pkts,omitempty"`      // surface: [status, d1, d2] gestures, in order
}

// --- Outbound message types (server -> browser) ---

// wsHierarchy / wsChainParams carry one component's metadata. Empty: nothing is
// loaded at that position (the host said so). Failed: the read never got an
// answer (busy channel, timeouts) — Data is a placeholder, and the client
// should ask again rather than show it as "no parameters".
type wsHierarchy struct {
	Type      string          `json:"type"`
	Slot      uint8           `json:"slot"`
	Component string          `json:"component"`
	Data      json.RawMessage `json:"data"`
	Module    string          `json:"module,omitempty"` // the module loaded there, when known
	Name      string          `json:"name,omitempty"`   // its module.json "name", for a card header
	Empty     bool            `json:"empty,omitempty"`
	Failed    bool            `json:"failed,omitempty"`
}

type wsChainParams struct {
	Type      string          `json:"type"`
	Slot      uint8           `json:"slot"`
	Component string          `json:"component"`
	Data      json.RawMessage `json:"data"`
	Empty     bool            `json:"empty,omitempty"`
	Failed    bool            `json:"failed,omitempty"`
}

type wsSlotInfo struct {
	Type string `json:"type"`
	Slot uint8  `json:"slot"`
	// Components maps component prefix -> loaded module id, keyed by the
	// entries of componentPrefixes ("synth", "fx1".."fx4", "midi_fx1"), so
	// new components ride free instead of growing this struct.
	Components map[string]string `json:"components"`
	// Legacy flat fields kept for any old client; mirror Components.
	Synth   string `json:"synth"`
	FX1     string `json:"fx1"`
	FX2     string `json:"fx2"`
	MidiFX1 string `json:"midi_fx1"`
}

type wsMasterFxInfo struct {
	Type string `json:"type"`
	FX1  string `json:"fx1"`
	FX2  string `json:"fx2"`
	FX3  string `json:"fx3"`
	FX4  string `json:"fx4"`
}

type wsParamUpdate struct {
	Type   string            `json:"type"`
	Slot   uint8             `json:"slot"`
	Params map[string]string `json:"params"`
}

// wsToolInfo reports the active overtake tool to the Tool tab.
// id == "" means no tool with a remote UI is currently loaded.
type wsToolInfo struct {
	Type string `json:"type"`
	ID   string `json:"id"`
}

type wsCustomUI struct {
	Type      string `json:"type"`
	Slot      uint8  `json:"slot"`
	Component string `json:"component"`
	URL       string `json:"url"`
}

type wsError struct {
	Type    string `json:"type"`
	Message string `json:"message"`
}

// componentPrefixes lists all component types in a shadow slot. This host
// carries FOUR audio-FX blocks per slot (fx3/fx4 are a fork divergence —
// any FX-block change must be checked at all four blocks).
var componentPrefixes = []string{"synth", "fx1", "fx2", "fx3", "fx4", "midi_fx1"}

// maxChainSlots mirrors SHADOW_CHAIN_INSTANCES in src/host/shadow_constants.h:
// 8 unified positions, not stock's 4.
const maxChainSlots = 8

// masterFxSlots lists the 4 master FX slot identifiers.
var masterFxSlots = []string{"fx1", "fx2", "fx3", "fx4"}

// NewRemoteUI creates a RemoteUI. shm/setRing may be nil (lazy connect on first use).
func NewRemoteUI(shm *ShmParams, setRing *ShmWebParamSetRing, basePath string, logger *slog.Logger) *RemoteUI {
	ru := newRemoteUI(shm, setRing, basePath, logger)
	ru.holdShm(shm)
	return ru
}

// holdShm keeps the manager's param mailbox while any page is connected.
func (ru *RemoteUI) holdShm(shm *ShmParams) {
	if shm != nil {
		shm.SetHold(func() bool { return ru.connected.Load() > 0 })
	}
}

func newRemoteUI(shm *ShmParams, setRing *ShmWebParamSetRing, basePath string, logger *slog.Logger) *RemoteUI {
	return &RemoteUI{
		shm:      shm,
		setRing:  setRing,
		basePath: basePath,
		logger:   logger,
		clients:  make(map[*ruClient]struct{}),
		surface:  &surfaceSink{path: shmRemoteSurfacePath},
		fetches:  make(map[string]*paramFetch),
		toolKick: make(chan string, 1),
	}
}

// overtakeParamPrefix is the param prefix for an active overtake tool's DSP
// The shim routes "overtake_dsp:<key>" GET/SET on the
// shadow_param ring straight to the loaded overtake DSP instance via
// shim_handle_param_special — the same path shadow_ui.js uses on-device.
const overtakeParamPrefix = "overtake_dsp:"

// setParam writes a param using the fast ring buffer if available,
// falling back to the old shared memory path.
func (ru *RemoteUI) setParam(slot uint8, key, value string) error {
	// Overtake-tool params: prefer the LOSSLESS web_param_set ring — drained by
	// the shim every SPI frame and dispatched straight to the overtake DSP (the
	// drain has an "overtake_dsp:" branch; requires the paired shim, deployed
	// together). Unlike the mailbox, ring entries cannot be stomped by the
	// device UI's fire-and-forget mailbox producer, which was killing overtake
	// edits in 500ms response timeouts (dropped beat-stretch/legato/nudge ops).
	// Oversized values (≥256B) still take the blocking mailbox (64KB cap).
	if strings.HasPrefix(key, overtakeParamPrefix) {
		if ring := ru.ensureSetRing(); ring != nil &&
			len(key) < webKeyLen && len(value) < webValueLen {
			if err := ring.SetParam(slot, key, value); err == nil {
				return nil
			}
			// Ring full/unwritable — fall through to the blocking mailbox
			// rather than dropping the edit (the loss class this path fixes).
		}
		if shm := ru.ensureShm(); shm != nil {
			return shm.SetParam(slot, key, value)
		}
		return fmt.Errorf("no shared memory available")
	}
	if ring := ru.ensureSetRing(); ring != nil {
		return ring.SetParam(slot, key, value)
	}
	if shm := ru.ensureShm(); shm != nil {
		return shm.SetParamFast(slot, key, value)
	}
	return fmt.Errorf("no shared memory available")
}

// paramAnswered reports whether err came from an ANSWERED request — the shim
// published an error response (authoritative, e.g. "no overtake DSP is
// loaded") — rather than a mailbox-contention timeout (idle/response), where
// the truth is simply unknown this tick. Conflating the two is what caused
// both the gone→arrived flap loop and, inverted, unreachable gone detection.
func paramAnswered(err error) bool {
	return err != nil && strings.Contains(err.Error(), "param get error")
}

// activeOvertakeToolID returns the module id of the overtake tool currently
// loaded that opts into a remote UI by answering the
// "overtake_dsp:module_id" probe. known=false means the answer could not be
// determined this tick (no shm / mailbox contention timeout) — callers must
// NOT treat that as "no tool". A genuine no-tool state is id=="" with
// known==true (the shim answers the GET with an error response when no
// overtake DSP is loaded — distinguished from a timeout by the error text,
// not wall-clock).
func (ru *RemoteUI) activeOvertakeToolID(slot uint8) (id string, known bool) {
	shm := ru.ensureShm()
	if shm == nil {
		return "", false
	}
	id, err := shm.GetParam(slot, overtakeParamPrefix+"module_id")
	if err != nil {
		return "", paramAnswered(err)
	}
	return id, true
}

// ensureSetRing attempts to open the web param set ring if not yet connected.
// mu-guarded: the eager connect loop races WS handlers here, and a double
// OpenShmWebParamSetRing would yield two ring objects whose per-object mutex
// no longer serializes writes to the one shared-memory ring.
func (ru *RemoteUI) ensureSetRing() *ShmWebParamSetRing {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	if ru.setRing != nil {
		return ru.setRing
	}
	ring := OpenShmWebParamSetRing()
	if ring != nil {
		ru.setRing = ring
		ru.logger.Info("web param set ring: connected (lazy)")
	}
	return ru.setRing
}

// ensureShm attempts to open shared memory if not yet connected.
// Returns the ShmParams (possibly nil if still unavailable). mu-guarded for
// the same double-open reason as ensureSetRing.
func (ru *RemoteUI) ensureShm() *ShmParams {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	if ru.shm != nil {
		return ru.shm
	}
	shm := OpenShmParams()
	if shm != nil {
		ru.shm = shm
		ru.holdShm(shm)
		ru.logger.Info("shared memory params: connected (lazy)")
		go shm.logStats(ru.logger)
	}
	return ru.shm
}

// Start launches the background poll loop, notify reader, and periodic refresh.
func (ru *RemoteUI) Start(ctx context.Context) {
	go ru.pollLoop(ctx)
	go ru.notifyLoop(ctx)
	go ru.mixerGrLoop(ctx)
	go ru.refreshLoop(ctx)
	go ru.toolTickLoop(ctx)
	go ru.setRingConnectLoop(ctx)
	go ru.extrasHeartbeatLoop(ctx)
}

// setRingConnectLoop connects the web param set ring EAGERLY at startup,
// retrying until the shim has created the segment. Lazy-on-first-use is not
// enough on this platform: something unlinks every /dev/shm/schwung-* segment
// shortly after stack start (early mmaps like the notify/params rings survive
// via their open mappings, but any LATER open gets ENOENT forever). Without
// this, the manager start races segment creation, the lazy open never
// succeeds, and overtake edits silently fall back to the stompable mailbox —
// re-introducing the 500ms-timeout dropped-edit failure the ring path exists
// to fix. Retry for ~2 min (covers slow boots), then give up quietly (the
// mailbox fallback still works, just degraded).
func (ru *RemoteUI) setRingConnectLoop(ctx context.Context) {
	for i := 0; i < 240; i++ {
		if ru.ensureSetRing() != nil {
			return
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(500 * time.Millisecond):
		}
	}
	ru.logger.Warn("web param set ring: gave up connecting — overtake edits will use the mailbox (degraded)")
}

// refreshLoop periodically re-reads all param values for subscribed slots.
// Catches any missed values from initial load or state drift. Runs every 5s
// with batched reads + yields to minimize impact on shadow_ui.js.
func (ru *RemoteUI) refreshLoop(ctx context.Context) {
	// Wait a long gap BETWEEN iterations rather than a fixed ticker interval.
	// sendInitialParamValues for a large module (Surge ~277 params) can take
	// 7–14 seconds; a 5s ticker would queue ticks and hammer the shm channel
	// continuously, starving handleSubscribe / sendHierarchy of access.
	const interval = 30 * time.Second

	for {
		select {
		case <-ctx.Done():
			return
		case <-time.After(interval):
		}

		shm := ru.ensureShm()
		if shm == nil {
			continue
		}

		activeSlots, _ := ru.activeSlotsAndMasterFx()
		for _, slot := range activeSlots {
			for _, comp := range componentPrefixes {
				modID, _, err := shm.TryGetParam(slot, comp+"_module")
				if err != nil || modID == "" {
					continue
				}
				// Read shm once and fan out to all subscribers of this slot.
				ru.broadcastInitialParamValues(ctx, slot, comp, ru.subscribedClients(slot))
			}
		}

		// Overtake-tool backstop: if any client is viewing the Tool tab and an
		// overtake tool is active, re-read its "overtake_dsp:state"
		// and fan out. (The web UI's own re-subscribe poll drives the fast live
		// sync; this 30s loop just catches drift.)
		if toolClients := ru.subscribedToolClients(); len(toolClients) > 0 {
			if toolID, ok, err := shm.TryGetParam(0, overtakeParamPrefix+"module_id"); ok && err == nil && toolID != "" {
				if params, hit := ru.fetchAllParams(0, "overtake_dsp"); hit {
					for _, c := range toolClients {
						ru.writeJSONTry(ctx, c, wsParamUpdate{Type: "param_update", Slot: 0, Params: params})
					}
				}
			}
		}
	}
}

// ServeHTTP upgrades the request to a WebSocket and handles messages.
func (ru *RemoteUI) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	// permessage-deflate: the rui_* JSON payloads are extremely repetitive
	// (step grids, note lists), and Move's WiFi is the bottleneck —
	// negotiated only when the browser offers it. A page may ask for none
	// with ?deflate=0: on iPhone and iPad the connection was failing every
	// few seconds while desktop browsers held it.
	compression := websocket.CompressionContextTakeover
	if r.URL.Query().Get("deflate") == "0" {
		compression = websocket.CompressionDisabled
	}
	conn, err := websocket.Accept(w, r, &websocket.AcceptOptions{
		// The library's own origin check, left ON: a browser page may connect
		// only from the address it reached the manager by (Origin host ==
		// Host), so a website open in a browser on the same network cannot
		// open this socket and write parameters. Every legitimate page is
		// served by the manager itself (its own pages, a module's web UI);
		// a client that is not a browser sends no Origin and is admitted.
		// Driving the surface asks more (surfaceOriginOK).
		CompressionMode: compression,
	})
	if err != nil {
		ru.logger.Error("websocket accept failed", "err", err)
		return
	}
	// What was negotiated, and for which browser — a bug report then says
	// which connections were compressed.
	ext := w.Header().Get("Sec-WebSocket-Extensions")
	if ext == "" {
		ext = "none"
	}
	ru.logger.Info("ws open", "deflate", ext, "ua", r.UserAgent())

	gone, markGone := context.WithCancel(r.Context())
	client := &ruClient{
		conn:      conn,
		subs:      make(map[uint8]bool),
		opened:    time.Now(),
		gone:      gone,
		markGone:  markGone,
		surfaceOK: surfaceOriginOK(r),
	}

	ru.mu.Lock()
	ru.clients[client] = struct{}{}
	ru.mu.Unlock()
	ru.connected.Add(1)

	defer func() {
		ru.mu.Lock()
		delete(ru.clients, client)
		ru.mu.Unlock()
		ru.connected.Add(-1)
		markGone()
		conn.Close(websocket.StatusNormalClosure, "bye")
		// a page that leaves mid-press must not leave a pad sounding or Shift
		// held on the device
		if rel := client.held.releases(); len(rel) > 0 {
			if err := ru.surface.push(rel); err != nil {
				ru.logger.Info("surface release failed", "err", err)
			}
		}
	}()

	go ru.watchHeld(gone, client)
	ru.readLoop(gone, client)
}

// A page holding something on the surface (a pad down, a knob touched) must
// keep answering, or its connection is closed and the release above lets go
// for it. A phone that drops off the WiFi sends no close: TCP keeps the dead
// socket open for minutes, and the pad stays down that long. Only a page that
// holds something is pinged. The pong is read by readLoop, so a reply waits
// out a slow handler there (a subscribe takes seconds) — hence a timeout well
// past that, not a tight one.
var (
	surfaceHoldPing    = 2 * time.Second
	surfaceHoldTimeout = 10 * time.Second
)

func (ru *RemoteUI) watchHeld(gone context.Context, c *ruClient) {
	t := time.NewTicker(surfaceHoldPing)
	defer t.Stop()
	for {
		select {
		case <-gone.Done():
			return
		case <-t.C:
		}
		if !c.held.any() {
			continue
		}
		ctx, cancel := context.WithTimeout(gone, surfaceHoldTimeout)
		err := c.conn.Ping(ctx)
		cancel()
		if err != nil && gone.Err() == nil {
			ru.logger.Info("ws: a page holding the surface stopped answering, closing it", "err", err)
			c.conn.CloseNow()
			return
		}
	}
}

// requireShm tries to connect shared memory and sends an error if unavailable.
// Returns true if shm is ready.
func (ru *RemoteUI) requireShm(ctx context.Context, c *ruClient) bool {
	if ru.ensureShm() != nil {
		return true
	}
	ru.sendError(ctx, c, "shared memory not available (Move may still be starting)")
	return false
}

// readLoop processes inbound messages from a single client.
func (ru *RemoteUI) readLoop(ctx context.Context, c *ruClient) {
	for {
		var msg wsMessage
		if err := wsjson.Read(ctx, c.conn, &msg); err != nil {
			// Client disconnected or context cancelled. At Info, with the
			// reason: a tester's page reconnected every few seconds and the
			// bug report could not say why.
			ru.logger.Info("ws closed", "err", err, "after", time.Since(c.opened).Round(time.Millisecond))
			return
		}

		switch msg.Type {
		case "subscribe":
			ru.handleSubscribe(ctx, c, msg)
		case "unsubscribe":
			ru.handleUnsubscribe(c, msg)
		case "set_param":
			ru.handleSetParam(ctx, c, msg)
		case "get_hierarchy":
			ru.handleGetHierarchy(ctx, c, msg)
		case "subscribe_master_fx":
			ru.handleSubscribeMasterFx(ctx, c)
		case "unsubscribe_master_fx":
			ru.handleUnsubscribeMasterFx(c)
		case "subscribe_mixer":
			ru.handleSubscribeMixer(ctx, c)
		case "listen_slot":
			// Listen-only: notify-ring fan-out for this position WITHOUT the
			// full subscribe seed — the Sound view already requests each
			// component itself and only needs device-side edits streamed.
			c.mu.Lock()
			c.subs[ru.slotFromMsg(msg)] = true
			c.mu.Unlock()
		case "unlisten_slot":
			c.mu.Lock()
			delete(c.subs, ru.slotFromMsg(msg))
			c.mu.Unlock()
		case "unsubscribe_mixer":
			c.mu.Lock()
			c.mixerSub = false
			c.mu.Unlock()
		case "subscribe_tool":
			ru.handleSubscribeTool(ctx, c)
		case "unsubscribe_tool":
			ru.handleUnsubscribeTool(c)
		case "refetch_tool":
			ru.handleRefetchTool(ctx, c)
		case "set_master_fx_param":
			ru.handleSetMasterFxParam(ctx, c, msg)
		case "surface":
			ru.handleSurface(ctx, c, msg)
		default:
			ru.sendError(ctx, c, "unknown message type: "+msg.Type)
		}
	}
}

func (ru *RemoteUI) handleSubscribe(ctx context.Context, c *ruClient, msg wsMessage) {
	slot := ru.slotFromMsg(msg)

	c.mu.Lock()
	c.subs[slot] = true
	busPanel := slot == 0 && isBusInsertComponent(msg.Component) && strings.HasPrefix(msg.Component, "move_fx:")
	if busPanel {
		if c.busPanels == nil {
			c.busPanels = make(map[string]bool)
		}
		c.busPanels[msg.Component] = true
	}
	c.mu.Unlock()
	// A panel opens after its block's module changed, and nothing else
	// watches a Move track's blocks: read its declaration afresh.
	if busPanel {
		ru.invalidateExtraKeys(slot, msg.Component)
	}

	ru.logger.Info("ws subscribe", "slot", slot, "component", msg.Component)

	if !ru.requireShm(ctx, c) {
		return
	}

	// A page that edits ONE component (a module's own editor embedded for
	// that position) asks for just that one: its metadata and values, plus
	// the slot settings when it is the instrument. Served as the whole slot,
	// an effect's page read the instrument's values too — Osirus's 150, one
	// by one — every time it connected.
	//
	// A Move track's insert block (move_fx:<n>:fx<k>) is such a component too:
	// the Sound view embeds an effect's panel there with this address, and
	// served as "the whole of slot 0" the panel got the first track's
	// instrument and never its own metadata or values.
	if msg.Component != "" && (isChainComponent(msg.Component) || isBusInsertComponent(msg.Component)) {
		comp := msg.Component
		if isChainComponent(comp) {
			ru.sendSlotInfo(ctx, c, slot)
		}
		mod, ok := ru.componentModule(slot, comp)
		if ok && mod == "" {
			return
		}
		ru.sendHierarchy(ctx, c, slot, comp, mod)
		ru.sendChainParams(ctx, c, slot, comp)
		if comp == "synth" {
			ru.sendSlotSettings(ctx, c, slot)
		}
		ru.sendInitialParamValues(ctx, c, slot, comp)
		return
	}

	// Send slot info (which components are loaded).
	ru.sendSlotInfo(ctx, c, slot)

	// Give the synth priority: send its custom_ui (if any) AND its hierarchy +
	// chain_params BEFORE the (potentially multi-second) sendSlotSettings retry
	// block. A data-driven custom UI (e.g. jv880 builds its controls from
	// chain_params) then has its metadata on the first request and renders
	// immediately instead of polling for it; embedded-layout UIs just start
	// loading sooner. The iframe seeds values from the parent cache on subscribe.
	if synthID, err := ru.shm.GetParam(slot, "synth_module"); err == nil && synthID != "" {
		if url := ru.findModuleWebUI(synthID); url != "" {
			ru.sendCustomUI(ctx, c, slot, "synth", url)
		}
		ru.sendHierarchy(ctx, c, slot, "synth", "")
		ru.sendChainParams(ctx, c, slot, "synth")
	}

	// Send slot-level settings + mapped knobs FIRST so the top of the UI
	// populates immediately — otherwise they'd be blocked behind potentially
	// many seconds of sendInitialParamValues for param-heavy modules.
	ru.sendSlotSettings(ctx, c, slot)

	// Send hierarchy and chain_params for the remaining components, plus initial
	// param values for every component (synth metadata already sent above).
	for _, comp := range componentPrefixes {
		if ctx.Err() != nil {
			return
		}
		moduleKey := comp + "_module"
		modID, err := ru.shm.GetParam(slot, moduleKey)
		if err != nil || modID == "" {
			continue
		}
		if comp != "synth" {
			// An audio/MIDI FX may ship its own web_ui.html too; the client
			// renders it inside that component's section.
			if url := ru.findModuleWebUI(modID); url != "" {
				ru.sendCustomUI(ctx, c, slot, comp, url)
			}
			ru.sendHierarchy(ctx, c, slot, comp, "")
			ru.sendChainParams(ctx, c, slot, comp)
		}
		// Fetch initial param values (one-time on subscribe).
		ru.sendInitialParamValues(ctx, c, slot, comp)
	}
}

// slotSettingKeys are the slot-level params to send to the web UI.
var slotSettingKeys = []string{
	"slot:volume", "slot:muted", "slot:soloed",
	"slot:receive_channel", "slot:forward_channel",
	"lfo1:enabled", "lfo1:shape", "lfo1:shape_name", "lfo1:rate_hz", "lfo1:rate_div",
	"lfo1:sync", "lfo1:depth", "lfo1:polarity", "lfo1:target", "lfo1:target_param",
	"lfo2:enabled", "lfo2:shape", "lfo2:shape_name", "lfo2:rate_hz", "lfo2:rate_div",
	"lfo2:sync", "lfo2:depth", "lfo2:polarity", "lfo2:target", "lfo2:target_param",
}

// readMany reads keys of one slot: in ONE bulk request when bulk is true and
// they fit, one by one otherwise — and one by one for any key the bulk read
// did not resolve (its "?") or a request it refused whole, so the bulk path
// can never change WHICH values arrive. retries applies to the single reads:
// a failed channel is retried, a host answer never is. A key the host
// refuses, or that never answered, is left out.
func (ru *RemoteUI) readMany(slot uint8, keys []string, bulk bool, retries int) (map[string]string, int) {
	out := make(map[string]string, len(keys))
	single := keys
	if bulk && len(keys) <= bulkMaxItems {
		if vals, err := ru.shm.GetParamsBulk(slot, keys); err != nil {
			ru.logger.Info("bulk read refused, reading one by one", "slot", slot, "keys", len(keys), "err", err)
		} else {
			single = nil
			for i, v := range vals {
				if v.Err != nil {
					single = append(single, keys[i])
				} else {
					out[keys[i]] = v.Value
				}
			}
		}
	}
	for _, k := range single {
		for try := 0; try < retries; try++ {
			val, err := ru.shm.GetParam(slot, k)
			if err == nil {
				out[k] = val
				break
			}
			if errors.Is(err, errParamRefused) {
				break // the host's "no such key" is an answer: left out, not retried
			}
			if try < retries-1 {
				time.Sleep(100 * time.Millisecond)
			}
		}
	}
	return out, len(single)
}

func (ru *RemoteUI) sendSlotSettings(ctx context.Context, c *ruClient, slot uint8) {
	// Slot settings + knob mappings (knob_N_name/_value), in one bulk read.
	// The single reads behind it retry a busy channel, so a transient busy
	// during subscribe doesn't leave dropdowns (recv/fwd channel etc.) stuck
	// defaulted to their first option instead of the real device value. One
	// by one these were 43 round trips — ~3.5 s of an instrument panel's
	// first open on the device (2026-11-09), before any of its values.
	if ctx.Err() != nil {
		return
	}
	keys := append([]string{}, slotSettingKeys...)
	for i := 1; i <= 8; i++ {
		keys = append(keys, fmt.Sprintf("knob_%d_name", i), fmt.Sprintf("knob_%d_value", i))
	}
	got, _ := ru.readMany(slot, keys, true, 3)
	params := make(map[string]string, len(got))
	for k, v := range got {
		if v != "" {
			params[k] = v
		}
	}

	if len(params) > 0 {
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: params})
	}
}

// sendInitialParamValues sends all current param values for a component.
// Prefers the module's "all" key (single shm call returning a JSON object of
// every value) for speed; falls back to fetching each chain_params entry
// individually when "all" isn't supported.
// initialBulkChunk: keys per bulk request on a panel's first read. Each
// chunk is answered inside ONE audio frame, every key's get_param in turn, so
// this bounds what a first read adds to a frame; the host's own cap is
// bulkMaxItems.
const initialBulkChunk = 32

func (ru *RemoteUI) sendInitialParamValues(ctx context.Context, c *ruClient, slot uint8, comp string) {
	// Fetch hierarchy-level params first so the preset browser (count/name)
	// populates BEFORE the slower value fetch — otherwise the user sees
	// "1/0 Preset 0" until all individual params arrive.
	ru.sendHierarchyParams(ctx, c, slot, comp)

	// Fast path: the module's "state" snapshot, every value in one
	// round-trip. It is not always every DECLARED param, though — dr32's
	// carries 2 of its 30 — so the declared params it left out are read
	// one by one below; a snapshot that covers them all costs nothing more.
	have := map[string]bool{}
	if state, ok := ru.fetchAllParams(slot, comp); ok {
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: state})
		for k := range state {
			have[k] = true
		}
	}

	all, ok := ru.readChainParams(slot, comp)
	if !ok {
		return
	}

	// Then the EXTRA KEYS (remote_ui_extras.go), before the declared sweep:
	// they are what a module's own panel draws with, and the ordinary
	// controls can populate a beat later. A live one read here is not read
	// again by the sweep, which would put its base back over it.
	if xb := ru.fetchExtraKeysFrom(slot, comp, all, have); len(xb) > 0 {
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: xb})
		for k := range xb {
			have[k] = true
		}
	}

	var params []chainParam
	for _, p := range all {
		if p.Key != "" && !have[comp+":"+p.Key] {
			params = append(params, p)
		}
	}
	if len(params) == 0 {
		return
	}

	// One read per component at a time: join the read in flight, if any.
	key := fmt.Sprintf("%d|%s", slot, comp)
	ru.fetchMu.Lock()
	if f := ru.fetches[key]; f != nil {
		ru.fetchMu.Unlock()
		if sofar := f.join(c, ctx); len(sofar) > 0 {
			ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: sofar})
		}
		ru.logger.Info("initial params: joined the read in flight", "slot", slot, "comp", comp)
		return
	}
	f := &paramFetch{vals: map[string]string{}}
	f.members = append(f.members, fetchMember{c, ctx})
	ru.fetches[key] = f
	ru.fetchMu.Unlock()
	defer func() {
		ru.fetchMu.Lock()
		delete(ru.fetches, key)
		ru.fetchMu.Unlock()
	}()

	ru.logger.Info("initial params: fetching", "slot", slot, "comp", comp, "count", len(params))

	// Read in chunks, yielding between them so shadow_ui.js gets time on the
	// shared param channel, and send each chunk at once so the browser fills
	// in progressively — to every page that asked.
	//
	// A chain component reads each chunk in ONE request (the host's `chain:`
	// bulk GET): one audio frame per chunk instead of one per value — a
	// 150-value instrument went from ~150 round trips to 3. A key the bulk
	// path does not resolve, or a chunk it refuses, is read one by one, so
	// switching paths can never change WHICH values arrive. master_fx: keys
	// resolve only on the single path, so they stay one by one.
	chunk := 8
	bulk := isChainComponent(comp)
	if bulk {
		chunk = initialBulkChunk
	}
	fetched := 0
	for lo := 0; lo < len(params); lo += chunk {
		if !f.anyoneLeft() {
			ru.logger.Info("initial params: abandoned (pages gone)", "slot", slot, "comp", comp, "fetched", fetched, "of", len(params))
			return
		}
		hi := min(lo+chunk, len(params))
		keys := make([]string, 0, hi-lo)
		for _, p := range params[lo:hi] {
			keys = append(keys, comp+":"+p.Key)
		}
		batch, _ := ru.readMany(slot, keys, bulk, 1)
		fetched += len(batch)
		if len(batch) > 0 {
			for _, m := range f.publish(batch) {
				ru.writeJSON(m.ctx, m.c, wsParamUpdate{Type: "param_update", Slot: slot, Params: batch})
			}
		}
		// Yield to let shadow_ui.js use the param channel
		time.Sleep(20 * time.Millisecond)
	}

	ru.logger.Info("initial params: done", "slot", slot, "comp", comp, "fetched", fetched)
}

// paramFetch is one component's one-by-one value read, shared by every page
// that asked for it while it ran.
type paramFetch struct {
	mu      sync.Mutex
	vals    map[string]string // every value read so far
	members []fetchMember
}

type fetchMember struct {
	c   *ruClient
	ctx context.Context // ends when that page's connection does
}

// join adds a page and returns what was read before it came. Under one lock
// with publish, so no batch is missed or sent twice: a batch published before
// the join is in the copy, one published after reaches the new member.
func (f *paramFetch) join(c *ruClient, ctx context.Context) map[string]string {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.members = append(f.members, fetchMember{c, ctx})
	sofar := make(map[string]string, len(f.vals))
	for k, v := range f.vals {
		sofar[k] = v
	}
	return sofar
}

// publish records a batch and returns the pages to send it to.
func (f *paramFetch) publish(batch map[string]string) []fetchMember {
	f.mu.Lock()
	defer f.mu.Unlock()
	for k, v := range batch {
		f.vals[k] = v
	}
	live := f.members[:0:0]
	for _, m := range f.members {
		if m.ctx.Err() == nil {
			live = append(live, m)
		}
	}
	f.members = live
	return append([]fetchMember(nil), live...)
}

// anyoneLeft: the read goes on while one page that asked is still there.
func (f *paramFetch) anyoneLeft() bool {
	f.mu.Lock()
	defer f.mu.Unlock()
	for _, m := range f.members {
		if m.ctx.Err() == nil {
			return true
		}
	}
	return false
}

// fetchAllParams reads the plugin's "state" key (a JSON object of every param
// value used for save/restore) and flattens it into a param_update payload.
// Returns (nil, false) if the module doesn't support "state". This is the
// expensive shm read, factored out so a single read can fan out to multiple
// subscribers (see broadcastInitialParamValues).
func (ru *RemoteUI) fetchAllParams(slot uint8, comp string) (map[string]string, bool) {
	raw, err := ru.shm.GetParam(slot, comp+":state")
	if err != nil || raw == "" || raw[0] != '{' {
		return nil, false
	}
	var values map[string]any
	if json.Unmarshal([]byte(raw), &values) != nil {
		// A "state" snapshot that filled the whole param buffer has almost
		// certainly truncated mid-token → invalid JSON → we drop it here and the
		// browser silently stops refreshing this component. Surface it so the
		// failure is diagnosable instead of a mystery "frozen" remote UI; the
		// module must gate its large snapshot fields below the 64KB cap.
		if len(raw) >= paramValueLen {
			ru.logger.Warn("remote UI: snapshot truncated at the param buffer cap → invalid JSON, dropping (component won't refresh)",
				"comp", comp, "cap", paramValueLen)
		}
		return nil, false
	}
	params := make(map[string]string, len(values))
	for k, v := range values {
		switch tv := v.(type) {
		case string:
			params[comp+":"+k] = tv
		case float64:
			params[comp+":"+k] = strconv.FormatFloat(tv, 'f', -1, 64)
		case bool:
			if tv {
				params[comp+":"+k] = "1"
			} else {
				params[comp+":"+k] = "0"
			}
		default:
			// Skip null/array/object fields
		}
	}
	if len(params) == 0 {
		return nil, false
	}
	return params, true
}

// broadcastInitialParamValues sends a component's full param set to every
// subscriber of a slot, reading shared memory ONCE and fanning the result out —
// instead of re-reading per client. Avoids redundant heavy shm reads (e.g. the
// jv880 365-param "state" blob) when multiple clients view the same slot, such
// as a popped-out window alongside the main tab. Falls back to the per-client
// streaming path for modules that don't support the "state" fast path.
func (ru *RemoteUI) broadcastInitialParamValues(ctx context.Context, slot uint8, comp string, clients []*ruClient) {
	if len(clients) == 0 {
		return
	}
	hierParams := ru.fetchHierarchyParams(slot, comp)
	allParams, ok := ru.fetchAllParams(slot, comp)
	if !ok {
		// No "state" fast path — fall back to per-client streaming (unchanged).
		for _, c := range clients {
			ru.sendInitialParamValues(ctx, c, slot, comp)
		}
		return
	}
	// The extra keys ride along, read once for every client too, and AFTER the
	// snapshot: it may carry a live extra's base under the same key.
	var extraParams map[string]string
	if declared, ok := ru.readChainParams(slot, comp); ok {
		have := make(map[string]bool, len(allParams))
		for k := range allParams {
			have[k] = true
		}
		extraParams = ru.fetchExtraKeysFrom(slot, comp, declared, have)
	}
	for _, c := range clients {
		if len(hierParams) > 0 {
			ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: hierParams})
		}
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: allParams})
		if len(extraParams) > 0 {
			ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: extraParams})
		}
	}
	ru.logger.Info("initial params: sent via 'state' (coalesced)", "slot", slot, "comp", comp, "count", len(allParams), "clients", len(clients))
}

// fetchHierarchyParams reads the preset-browser params (count_param, list_param,
// name_param) referenced by the ui_hierarchy and returns their values. Factored
// out of sendHierarchyParams so the read can fan out to multiple subscribers.
func (ru *RemoteUI) fetchHierarchyParams(slot uint8, comp string) map[string]string {
	raw, err := ru.shm.GetParam(slot, comp+":ui_hierarchy")
	if err != nil || raw == "" {
		return nil
	}

	// Parse just enough to extract level params
	var hier struct {
		Levels map[string]struct {
			ListParam  string `json:"list_param"`
			CountParam string `json:"count_param"`
			NameParam  string `json:"name_param"`
		} `json:"levels"`
	}
	if json.Unmarshal([]byte(raw), &hier) != nil {
		return nil
	}

	params := make(map[string]string)
	seen := make(map[string]bool)
	for _, level := range hier.Levels {
		for _, key := range []string{level.ListParam, level.CountParam, level.NameParam} {
			if key == "" || seen[key] {
				continue
			}
			seen[key] = true
			fullKey := comp + ":" + key
			if val, err := ru.shm.GetParam(slot, fullKey); err == nil && val != "" {
				params[fullKey] = val
			}
		}
	}
	return params
}

// sendHierarchyParams extracts preset-browser params (count_param, list_param,
// name_param) from the ui_hierarchy and sends their values to one client.
func (ru *RemoteUI) sendHierarchyParams(ctx context.Context, c *ruClient, slot uint8, comp string) {
	params := ru.fetchHierarchyParams(slot, comp)
	if len(params) > 0 {
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: slot, Params: params})
	}
}

func (ru *RemoteUI) handleUnsubscribe(c *ruClient, msg wsMessage) {
	slot := ru.slotFromMsg(msg)
	c.mu.Lock()
	delete(c.subs, slot)
	if slot == 0 {
		c.busPanels = nil
	}
	c.mu.Unlock()
	ru.logger.Info("ws unsubscribe", "slot", slot)
}

func (ru *RemoteUI) handleSetParam(ctx context.Context, c *ruClient, msg wsMessage) {
	if !ru.requireShm(ctx, c) {
		return
	}
	slot := ru.slotFromMsg(msg)
	if msg.Key == "" {
		ru.sendError(ctx, c, "set_param requires key")
		return
	}
	if reason := browserWriteRefusal(msg.Key); reason != "" {
		ru.logger.Warn("set_param refused", "slot", slot, "key", msg.Key, "reason", reason)
		ru.sendError(ctx, c, "set_param refused: "+reason)
		return
	}
	// Mixer wire keys (chain:<n>:/move_fx:<n>:) carry their own address —
	// translate to (slot, mailbox key) and ignore the message's slot field.
	if s, k, ok := mixerWireToShm(msg.Key); ok {
		if err := ru.setParam(s, k, msg.Value); err != nil {
			ru.logger.Error("mixer set failed", "key", msg.Key, "err", err)
			ru.sendError(ctx, c, "set_param failed: "+err.Error())
		}
		return
	}
	// Overtake CONTENT edits mark the sender mid-edit: snapshot echoes back to
	// it are suppressed for a short window (see ruClient.toolQuietUntil) — its
	// optimistic UI rejects them anyway. Selection/transport/focus keys are
	// EXEMPT: for those the snapshot IS the requested data (the newly selected
	// clip's notes, the focused CC lane), not an echo — arming quiet for them
	// just made the client's own request feel laggy.
	// STORM-ONLY: a single discrete edit (beat stretch, legato, one note op)
	// does NOT arm the window — the browser can't optimistically render
	// destructive ops, so the snapshot echo IS the result and deferring it
	// just reads as lag. Only a rapid successive stream (knob drag, note
	// drag) arms it; the optimistic UI covers those.
	if strings.HasPrefix(msg.Key, overtakeParamPrefix) &&
		!strings.HasSuffix(msg.Key, "_ruisel") &&
		!strings.HasSuffix(msg.Key, ":transport") &&
		!strings.HasSuffix(msg.Key, "_cc_focus") {
		now := time.Now()
		c.mu.Lock()
		if now.Sub(c.toolLastEditAt) < 250*time.Millisecond {
			c.toolQuietUntil = now.Add(300 * time.Millisecond)
		}
		c.toolLastEditAt = now
		c.mu.Unlock()
	}
	if err := ru.setParam(slot, msg.Key, msg.Value); err != nil {
		ru.logger.Error("set_param failed", "slot", slot, "key", msg.Key, "err", err)
		ru.sendError(ctx, c, "set_param failed: "+err.Error())
		return
	}

	// After setting a preset-related param, re-read all component params
	// plus hierarchy params (preset name/count) and push to all subscribers.
	// A preset change reshuffles every param inside the module, so we need
	// to refetch the full set — not just the preset metadata.
	parts := strings.SplitN(msg.Key, ":", 2)
	if len(parts) == 2 {
		comp := parts[0]
		paramKey := parts[1]
		if paramKey == "preset" || paramKey == "preset_index" || strings.HasSuffix(paramKey, "_index") {
			go func() {
				time.Sleep(50 * time.Millisecond) // Let the plugin process the change
				// Read shm once and fan out to all subscribers of this slot.
				ru.broadcastInitialParamValues(ctx, slot, comp, ru.subscribedClients(slot))
			}()
		} else if rc, ok := extrasComponentOf(msg.Key); ok {
			// a chain position, or a Move track's insert block
			ru.scheduleComponentRefetch(ctx, slot, rc)
		}
	}
}

// refetchDebounce is how long after the LAST write of a gesture the component's
// params are re-read. Long enough that a knob drag produces one re-read at the
// end rather than one per sample, short enough to read as immediate.
var refetchDebounce = 250 * time.Millisecond

// scheduleComponentRefetch re-reads a component's params shortly after a write
// and pushes them to every subscriber.
//
// The manager does NOT poll params (that starved the device UI of the shared
// param channel), and the notify ring carries what the HOST announces — so
// after a set_param the browser knows the key it just wrote and nothing a
// module moved in answer to it. A MACRO changes several params, and the ones
// it moved stayed stale on screen until the page was reloaded (upstream's
// case: a delay's TIME knob drives repeat_rate, and the readout computed from
// repeat_rate sat at the old delay while the echo audibly moved).
//
// Debounced rather than immediate, and coalesced per component, because a knob
// drag is a stream of writes and each re-read is a full param sweep over the
// same channel the device UI is using. One sweep per gesture, not per sample.
// The preset re-read above has always done the same for the one case anybody
// had hit.
func (ru *RemoteUI) scheduleComponentRefetch(ctx context.Context, slot uint8, comp string) {
	k := fmt.Sprintf("%d|%s", slot, comp)

	ru.refetchMu.Lock()
	defer ru.refetchMu.Unlock()
	if ru.refetchTimers == nil {
		ru.refetchTimers = make(map[string]*time.Timer)
	}
	if t, ok := ru.refetchTimers[k]; ok {
		// Still within the window — push it out rather than stacking a second.
		t.Reset(refetchDebounce)
		return
	}
	ru.refetchTimers[k] = time.AfterFunc(refetchDebounce, func() {
		ru.refetchMu.Lock()
		delete(ru.refetchTimers, k)
		ru.refetchMu.Unlock()

		clients := ru.componentWatchers(slot, comp)
		if len(clients) == 0 {
			return
		}
		ru.broadcastInitialParamValues(ctx, slot, comp, clients)
	})
}

func (ru *RemoteUI) handleGetHierarchy(ctx context.Context, c *ruClient, msg wsMessage) {
	if !ru.requireShm(ctx, c) {
		return
	}
	slot := ru.slotFromMsg(msg)
	// Component-targeted request (the Sound view): serve ONE component, which
	// may be any component string the host routes — chain components ("synth",
	// "fx1".."fx4", "midi_fx1") on the slot, or a Move bus's insert block
	// ("move_fx:<1-4>:fx<1-4>") on slot 0 — the exact keys the on-device
	// editor builds. hierarchy + chain_params + current values, one shot.
	if msg.Component != "" {
		comp := msg.Component
		// Nothing loaded at a chain position: say so at once. One host-owned
		// read, instead of a hierarchy, a param list and values that all come
		// back empty — measured on the device, each empty position held the
		// queue up by 0.4–2 s, and the instrument waited behind them.
		module := ""
		if isChainComponent(comp) {
			mod, ok := ru.readParam(slot, comp+"_module", 2)
			if ok && mod == "" {
				ru.writeJSON(ctx, c, wsHierarchy{Type: "hierarchy", Slot: slot, Component: comp, Data: json.RawMessage(`{}`), Empty: true})
				ru.writeJSON(ctx, c, wsChainParams{Type: "chain_params", Slot: slot, Component: comp, Data: json.RawMessage(`[]`), Empty: true})
				return
			}
			module = mod
		} else if isBusInsertComponent(comp) {
			// A Move track's insert block names its module by dsp PATH; the
			// id behind it is what a card shows and looks a panel up by.
			// Without it an effect there never got its own panel or name.
			module, _ = ru.componentModule(slot, comp)
		}
		ru.sendHierarchy(ctx, c, slot, comp, module)
		ru.sendChainParams(ctx, c, slot, comp)
		// Values in the BACKGROUND: the metadata of every position the client
		// asked for arrives first, and the values fill in behind it. Served in
		// line, one module with many values held the next position's card
		// back (dr32's 28 one-by-one reads kept FX 1 waiting ~4 s).
		go ru.sendInitialParamValues(ctx, c, slot, comp)
		return
	}
	ru.sendSlotInfo(ctx, c, slot)
	for _, comp := range componentPrefixes {
		moduleKey := comp + "_module"
		modID, err := ru.shm.GetParam(slot, moduleKey)
		if err != nil || modID == "" {
			continue
		}
		// Any component may ship a web_ui.html, not just the synth: an audio
		// or MIDI FX gets its panel too (the client keys custom UIs by
		// component).
		if url := ru.findModuleWebUI(modID); url != "" {
			ru.sendCustomUI(ctx, c, slot, comp, url)
		}
		ru.sendHierarchy(ctx, c, slot, comp, "")
		ru.sendChainParams(ctx, c, slot, comp)
	}
}

// handleSubscribeMixer marks the client for mixer fan-out and seeds it with
// the full strip surface: 8 chain positions + 4 Move buses × 6 strip keys
// and the channel strip's bulk read,
// plus each chain position's instrument identity for the badge. The seed is
// serial mailbox reads (~72 × ~3ms ≈ 220ms) in a goroutine so another
// client's latency never rides on it; live updates thereafter come from the
// notify ring, which the host already fires on every strip set.
func (ru *RemoteUI) handleSubscribeMixer(ctx context.Context, c *ruClient) {
	c.mu.Lock()
	c.mixerSub = true
	c.mu.Unlock()
	mixerGrResend()
	ru.logger.Info("ws subscribe mixer")
	if !ru.requireShm(ctx, c) {
		return
	}
	go func() {
		params := make(map[string]string)
		for n := 0; n < maxChainSlots; n++ {
			for _, k := range mixerSeedKeys {
				if v, err := ru.shm.GetParam(uint8(n), "slot:"+k); err == nil {
					params["chain:"+strconv.Itoa(n)+":"+k] = v
				}
			}
			if v, err := ru.shm.GetParam(uint8(n), "slot:strip"); err == nil {
				mixerExpandStrip("chain:"+strconv.Itoa(n)+":", v, params)
			}
			if id, err := ru.shm.GetParam(uint8(n), "synth_module"); err == nil {
				params["chain:"+strconv.Itoa(n)+":synth_module"] = id
				if id != "" {
					params["chain:"+strconv.Itoa(n)+":synth_name"] = ru.moduleDisplayName(id)
				}
			}
		}
		for b := 1; b <= moveBusCount; b++ {
			for _, k := range mixerSeedKeys {
				key := "move_fx:" + strconv.Itoa(b) + ":" + k
				if v, err := ru.shm.GetParam(0, key); err == nil {
					params[key] = v
				}
			}
			if v, err := ru.shm.GetParam(0, "move_fx:"+strconv.Itoa(b)+":strip"); err == nil {
				mixerExpandStrip("move_fx:"+strconv.Itoa(b)+":", v, params)
			}
		}
		// QUEUED, never dropped: this is the only time the page gets every
		// position's values and instrument name — writeJSONTry would discard it
		// whenever another write to this client is in flight (the Sound view
		// asks for every card's metadata at the same moment), and the page
		// then shows "no instrument" until a reload wins the race. Already off
		// the read loop, so waiting for the write lock costs nothing.
		ru.mixerNoteComp(params)
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: 0, Params: params})
	}()
}

// moduleDisplayName resolves a module id to its module.json "name" (cached).
// User-facing surfaces name a track's INSTRUMENT, so the badge should read
// "OB-Xd", not "obxd", wherever the manifest provides it.
func (ru *RemoteUI) moduleDisplayName(id string) string {
	ru.mu.Lock()
	if ru.moduleNames == nil {
		ru.moduleNames = make(map[string]string)
	}
	if n, ok := ru.moduleNames[id]; ok {
		ru.mu.Unlock()
		return n
	}
	ru.mu.Unlock()
	name := id
	for _, cat := range moduleCategoryDirs {
		data, err := os.ReadFile(filepath.Join(ru.basePath, "modules", cat, id, "module.json"))
		if err != nil {
			continue
		}
		var m struct {
			Name string `json:"name"`
		}
		if json.Unmarshal(data, &m) == nil && m.Name != "" {
			name = m.Name
		}
		break
	}
	ru.mu.Lock()
	ru.moduleNames[id] = name
	ru.mu.Unlock()
	return name
}

func (ru *RemoteUI) handleSubscribeMasterFx(ctx context.Context, c *ruClient) {
	c.mu.Lock()
	c.masterFxSub = true
	c.mu.Unlock()

	ru.logger.Info("ws subscribe master_fx")

	if !ru.requireShm(ctx, c) {
		return
	}

	// Send master FX info (which modules are loaded).
	ru.sendMasterFxInfo(ctx, c)

	// Send hierarchy and chain_params for each loaded master FX slot.
	for _, fxSlot := range masterFxSlots {
		moduleKey := "master_fx:" + fxSlot + ":module"
		modID, err := ru.shm.GetParam(0, moduleKey)
		if err != nil || modID == "" {
			continue
		}
		compName := "master_fx:" + fxSlot
		// A Master FX position is an ordinary audio FX in a different place,
		// so it may ship a web_ui.html exactly as it does in a chain slot.
		// Its module key holds a dsp PATH, hence masterFxModuleID.
		if url := ru.findModuleWebUI(masterFxModuleID(modID)); url != "" {
			ru.sendCustomUI(ctx, c, 0, compName, url)
		}
		ru.sendHierarchy(ctx, c, 0, compName, "")
		ru.sendChainParams(ctx, c, 0, compName)
		ru.sendInitialParamValues(ctx, c, 0, compName)
	}
}

func (ru *RemoteUI) handleUnsubscribeMasterFx(c *ruClient) {
	c.mu.Lock()
	c.masterFxSub = false
	c.mu.Unlock()
	ru.logger.Info("ws unsubscribe master_fx")
}

// handleSubscribeTool serves the active overtake tool's remote UI. An overtake
// tool occupies no chain slot — its DSP is dlopen'd in the shim
// as overtake_dsp_gen_inst and addressed via the "overtake_dsp:" prefix. We
// discover it by probing overtake_dsp:module_id, serve its web_ui.html under
// the "tool" component, and seed values from overtake_dsp:state. A tool_info
// with id=="" tells the Tool tab that nothing is loaded.
func (ru *RemoteUI) handleSubscribeTool(ctx context.Context, c *ruClient) {
	c.mu.Lock()
	c.toolSub = true
	c.toolSynced = false // force the next poll to do a full fetch
	c.toolLastSnap = nil
	c.mu.Unlock()

	ru.logger.Info("ws subscribe tool")

	if !ru.requireShm(ctx, c) {
		return
	}

	toolID, known := ru.activeOvertakeToolID(0)
	if !known {
		// Contention at subscribe time — do NOT seed "no tool" (the client
		// subscribes exactly once; a false empty seed dead-ends the tab).
		// Fall back to the cached id if a tool is latched present.
		ru.mu.Lock()
		if ru.toolPresent {
			toolID = ru.toolID
		}
		ru.mu.Unlock()
	}
	if toolID != "" {
		// Consume the arrival edge BEFORE any network write: this client is
		// being seeded right here, and it became visible to the ticker's
		// subscribedToolClients() the moment toolSub was set above — if the
		// ticker won the edge race mid-seed it would announceToolArrival a
		// second custom_ui and reload the just-built iframe.
		ru.markToolPresent()
	}
	ru.writeJSON(ctx, c, wsToolInfo{Type: "tool_info", ID: toolID})
	if toolID == "" {
		return
	}
	if url := ru.findModuleWebUI(toolID); url != "" {
		ru.sendCustomUI(ctx, c, 0, "tool", url)
	}
	// Seed the tool's params from overtake_dsp:state (flat snapshot fields).
	if params, ok := ru.fetchAllParams(0, "overtake_dsp"); ok {
		ru.writeJSON(ctx, c, wsParamUpdate{Type: "param_update", Slot: 0, Params: params})
	}
	ru.logger.Info("ws subscribe: served overtake tool remote UI", "tool", toolID)
}

func (ru *RemoteUI) handleUnsubscribeTool(c *ruClient) {
	c.mu.Lock()
	c.toolSub = false
	c.toolSynced = false
	c.toolLastSnap = nil
	c.mu.Unlock()
	ru.logger.Info("ws unsubscribe tool")
}

// handleRefetchTool is retained only so browsers that still send "refetch_tool"
// on a timer don't get an "unknown message type" error. It is now a NO-OP: the
// server-side toolTickLoop drives all Tool-tab updates (coalesced across clients
// + rev-gated). A per-client poll here would double-read the shm channel and
// race the ticker on the per-client rev cursors. Updates still reach the browser
// via pushed param_update messages, exactly as before.
func (ru *RemoteUI) handleRefetchTool(_ context.Context, _ *ruClient) {}

// toolTickLoop drives the overtake-tool remote UI from the SERVER, replacing the
// per-client browser-driven "refetch_tool" poll. When >=1 client is viewing the
// Tool tab it reads the tool's cheap "rui_poll" digest once per tick and does the
// single expensive "state" read only on a rev change — fanned out to every stale
// tool client at once (coalesced: N tabs = 1 read, not N). Between edits it
// pushes only the moving playhead. With no tool clients it touches no shm at all.
//
// Cadence adapts: ~100ms while a tool is actively playing/editing (tighter than
// the old browser 150–500ms poll → snappier device→browser sync), backing off
// when a tool tab is open but idle so steady-state shm traffic stays low.
func (ru *RemoteUI) toolTickLoop(ctx context.Context) {
	const noClientsInterval = 500 * time.Millisecond
	const idleInterval = 400 * time.Millisecond
	const liveInterval = 100 * time.Millisecond
	// While the shim is pushing rui_poll digests through the notify ring (F4
	// push path), kicks are the primary update source and the poll degrades to
	// a slow backstop that only catches a stalled/overflowed ring.
	const pushBackstopInterval = 2 * time.Second
	const notifyFreshWindow = 15 * time.Second
	const retryInterval = 150 * time.Millisecond
	interval := noClientsInterval
	for {
		var kicked string
		select {
		case <-ctx.Done():
			return
		case kicked = <-ru.toolKick:
		case <-time.After(interval):
		}
		clients := ru.subscribedToolClients()
		if len(clients) == 0 {
			interval = noClientsInterval
			continue
		}
		shm := ru.ensureShm()
		if shm == nil {
			interval = idleInterval
			continue
		}
		active, pending := ru.serviceToolClients(ctx, shm, clients, kicked)
		ru.mu.Lock()
		notifyFresh := !ru.lastToolNotify.IsZero() && time.Since(ru.lastToolNotify) < notifyFreshWindow
		ru.mu.Unlock()
		switch {
		case pending:
			// A stale client was deferred (edit-quiet window or full-read
			// throttle) — retry soon so it syncs right after the window.
			interval = retryInterval
		case notifyFresh:
			interval = pushBackstopInterval
		case active:
			interval = liveInterval
		default:
			interval = idleInterval
		}
	}
}

// serviceToolClients performs one rev-gated tool poll and fans the result out to
// all Tool-tab clients. A single shm read per tick; the per-client rev/tick
// cursors (guarded by c.mu) decide who receives the full snapshot vs. just the
// playhead. Returns true when the tool is "active" (playing, content changed, or
// the channel was busy mid-edit) so the caller keeps the tighter cadence.
func (ru *RemoteUI) serviceToolClients(ctx context.Context, shm *ShmParams, clients []*ruClient, kicked string) (active, pending bool) {
	var digest string
	if kicked != "" {
		// Shim-pushed digest (notify ring) — no shm read needed at all.
		digest = kicked
	} else {
		var ok bool
		var err error
		digest, ok, err = shm.TryGetParam(0, overtakeParamPrefix+"rui_poll")
		if !ok {
			// Mutex busy (a concurrent SetParam or another read). SKIP this tick
			// rather than escalate to the heavy "state" read — escalating on
			// contention defeats the rev-gate exactly when the channel is busiest
			// (self-amplifying under load). Stay on the fast cadence: busy means a
			// user is actively editing, so we want to catch up promptly.
			return true, false
		}
		if err != nil {
			if paramAnswered(err) {
				// The shim ANSWERED with an error: no overtake DSP is serving
				// rui_poll — either no tool is loaded (gone path below) or a
				// legacy tool without the key (module_id disambiguates).
				// Genuine unloads surface as exactly this, so it must flow
				// into the no-digest path or tool-gone becomes unreachable.
				digest = ""
			} else {
				// Contention timeout — NOT evidence the tool is gone. Treating
				// it as absence made the manager flap gone→arrived every few
				// seconds under device-side param load: each false arrival
				// reset every client's cursors and re-pushed a full snapshot.
				// Skip the tick; the next poll/kick retries.
				return true, false
			}
		}
	}
	if digest == "" {
		// No digest: either no active overtake tool, or a tool that predates the
		// cheap rui_poll key. One module_id read (only on this cold path) tells
		// them apart, so we can notify the Tool tab when its tool goes away.
		id, idKnown := ru.activeOvertakeToolID(0)
		if !idKnown {
			// Contention — can't tell if the tool is gone. Never signal gone
			// on uncertainty (flap loop); skip and let the next tick decide.
			return true, false
		}
		if id == "" {
			// DEBOUNCE: require several consecutive confirmed-absent ticks
			// before telling clients the tool is gone. A single ambiguous
			// answer (a stomped mailbox can also produce an answered error)
			// put clients into a dead "no tool" state mid-session.
			ru.mu.Lock()
			ru.toolGoneStreak++
			confirmed := ru.toolGoneStreak >= 3
			ru.mu.Unlock()
			if !confirmed {
				return true, false
			}
			ru.signalToolGone(ctx, clients)
			return false, false
		}
		ru.mu.Lock()
		ru.toolID = id
		ru.mu.Unlock()
		ru.maybeAnnounceArrival(ctx, clients)
		// Legacy tool without rui_poll → one coalesced full fetch for all.
		if params, hit := ru.fetchAllParams(0, "overtake_dsp"); hit {
			for _, c := range clients {
				ru.writeJSONTry(ctx, c, wsParamUpdate{Type: "param_update", Slot: 0, Params: params})
			}
		}
		return true, false
	}
	ru.maybeAnnounceArrival(ctx, clients)
	rev, on, tick, bpm, devms := parseRuiPoll(digest)
	// rui_play frame (used by BOTH the snapshot path — play-state edges must
	// ride along — and the playhead path).
	play := ruiPlayFrame(on, tick, bpm, devms)
	playUpdate := wsParamUpdate{Type: "param_update", Slot: 0,
		Params: map[string]string{overtakeParamPrefix + "rui_play": play}}

	// Which clients need the full snapshot (rev changed, or first sync)?
	// A client inside its edit-quiet window is deferred, not served: it is
	// mid-edit, its optimistic UI rejects echoes of its own edits, and echoing
	// a ~150KB snapshot per knob tick is what melted the WiFi link.
	tnow := time.Now()
	needFull := false
	for _, c := range clients {
		c.mu.Lock()
		stale := !c.toolSynced || rev != c.toolLastRev
		quiet := tnow.Before(c.toolQuietUntil)
		c.mu.Unlock()
		if stale && quiet {
			pending = true
		}
		if stale && !quiet {
			needFull = true
		}
	}
	if needFull {
		// Global full-read throttle: a rapid edit stream bumps rev per
		// set_param; without this the kick path does back-to-back 64KB reads
		// + full pushes. Deferred work is picked up by the retry cadence.
		ru.mu.Lock()
		throttled := time.Since(ru.lastToolFull) < 300*time.Millisecond
		if !throttled {
			ru.lastToolFull = tnow
		}
		ru.mu.Unlock()
		if throttled {
			return true, true
		}
		params, hit := ru.fetchAllParams(0, "overtake_dsp") // ONE read, fanned out
		// The shim serves "state" from a worker-maintained cache that may be
		// one rev behind the digest. The blob carries its own rui_rev — sync
		// cursors to what we actually RECEIVED, and if it's older than the
		// digest, keep pending so the retry cadence re-pulls (the shim kicks
		// its cache refresh on the stale read).
		blobRev := rev
		if hit {
			if s, ok := params[overtakeParamPrefix+"rui_rev"]; ok {
				if v, perr := strconv.ParseInt(s, 10, 64); perr == nil {
					blobRev = v
				}
			}
			if blobRev < rev {
				// Stale cache served — re-pull soon. (blobRev > rev just means
				// the blob was serialized after the digest read: fresher, fine.)
				pending = true
			}
		} else {
			pending = true // cold shim cache / busy channel — retry soon
		}
		if hit {
			for _, c := range clients {
				c.mu.Lock()
				stale := !c.toolSynced || rev != c.toolLastRev
				quiet := time.Now().Before(c.toolQuietUntil)
				lastSnap := c.toolLastSnap
				c.mu.Unlock()
				if !stale {
					continue
				}
				if quiet {
					pending = true // sync right after the quiet window
					continue
				}
				// DELTA: a synced client gets only the keys that changed since
				// the snapshot it last acked — a note edit changes rui_notes +
				// rui_rev while the session grid, drum lanes and index ride
				// along unchanged, so the typical push drops from ~64KB to a
				// few hundred bytes. Two invariants: diff the key SETS, not
				// just values (the browser kv cache is sticky, so a key that
				// left the snapshot — rui_cc when cc focus closes — must be
				// sent as "" rather than omitted or it pins stale forever);
				// and anything that resets toolSynced nils toolLastSnap, so a
				// fresh/rejoining client always gets the FULL map.
				payload := snapshotDelta(lastSnap, params)
				// Non-blocking dispatch: on drop (a write to this client is
				// still in flight) the cursors stay stale, so the next tick
				// retries — a wedged client can't stall the whole fan-out.
				if !ru.writeJSONTry(ctx, c, wsParamUpdate{Type: "param_update", Slot: 0, Params: payload}) {
					pending = true
					continue
				}
				c.mu.Lock()
				c.toolSynced = true
				c.toolLastRev = blobRev
				c.toolLastTick = tick
				c.toolLastSnap = params
				edge := on != c.toolLastOn
				c.mu.Unlock()
				// A play-STATE edge must ride along with the snapshot: the
				// state blob does NOT carry the on flag (rui_play is the
				// browser's only source of it), and this branch returns before
				// the playhead section — advancing toolLastOn here without
				// sending rui_play would swallow the edge FOREVER (a hardware
				// stop coinciding with a rev bump left the browser playhead
				// free-running indefinitely). Dispatch it; on drop leave the
				// cursor so the playhead section retries within retryInterval.
				if edge {
					if ru.writeJSONTry(ctx, c, playUpdate) {
						c.mu.Lock()
						c.toolLastOn = on
						c.mu.Unlock()
					} else {
						pending = true
					}
				}
			}
		}
		return true, pending
	}

	// No content change → push the playhead. While playing that's the moving
	// tick; a play-STATE edge must also be pushed even when on=false — without
	// the stop edge the browser's animated playhead free-runs long after
	// transport stops (rui_play pushes are its only source of the on flag).
	// Rate-limit moving-playhead pushes per client (~400ms): the browser
	// free-runs its own BPM clock and only needs phase corrections, and the
	// Move's WiFi delivers small frames in bursty clumps — a ~100ms stream
	// congested the link and starved snapshot pushes behind it. Play-state
	// EDGES are exempt (always pushed immediately).
	const playheadMinInterval = 400 * time.Millisecond
	now := time.Now()
	for _, c := range clients {
		c.mu.Lock()
		edge := on != c.toolLastOn
		changed := edge || (on && tick != c.toolLastTick &&
			now.Sub(c.toolPlayAt) >= playheadMinInterval)
		c.mu.Unlock()
		if !changed {
			continue
		}
		if !ru.writeJSONTry(ctx, c, playUpdate) {
			continue // dropped — cursors untouched, next tick retries
		}
		c.mu.Lock()
		c.toolLastOn = on
		c.toolLastTick = tick
		c.toolPlayAt = now
		c.mu.Unlock()
	}
	return on, pending
}

// snapshotDelta returns the keys of cur that changed vs last, plus last's keys
// missing from cur as "" (the browser kv cache is sticky — an omitted key pins
// its stale value forever, so removal must be an explicit empty write). A nil
// last means "no acked snapshot": the full map is returned so fresh or
// rejoining clients never start from a delta.
func snapshotDelta(last, cur map[string]string) map[string]string {
	if last == nil {
		return cur
	}
	delta := make(map[string]string)
	for k, v := range cur {
		if old, ok := last[k]; !ok || old != v {
			delta[k] = v
		}
	}
	for k := range last {
		if _, ok := cur[k]; !ok {
			delta[k] = ""
		}
	}
	return delta
}

// cachedToolID returns the last known overtake tool id without touching the
// mailbox — the landing route uses it so a page load never loses a race with
// device-side param traffic (the probe path stays as the cold-start fallback).
func (ru *RemoteUI) cachedToolID() (string, bool) {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	return ru.toolID, ru.toolPresent && ru.toolID != ""
}

// markToolPresent latches that an overtake tool is currently active, so a later
// transition to "no tool" fires exactly one tool-gone signal. Returns true when
// this call is the not-present -> present EDGE (a fresh arrival).
func (ru *RemoteUI) markToolPresent() bool {
	ru.mu.Lock()
	arrived := !ru.toolPresent
	ru.toolPresent = true
	ru.mu.Unlock()
	return arrived
}

// announceToolArrival is the mirror of signalToolGone: tells subscribed
// Tool-tab clients that an overtake tool has (re)appeared. Without it a Tool
// tab opened BEFORE the tool loads (or across an on-device tool swap) sits on
// "No tool loaded" indefinitely — the browser subscribes exactly once and
// nothing re-announces. Sends tool_info + custom_ui per client (ordered within
// a per-client goroutine) and marks every client unsynced so the ticker's
// normal path fans out a fresh snapshot in the same pass.
// maybeAnnounceArrival consumes the not-present→present edge and announces the
// arrival. If the announce cannot complete (module_id unreadable under
// contention), the edge is UN-latched so the next tick retries — consuming the
// edge and then silently failing left clients in a dead "no tool" state with
// snapshots streaming past them (the "browser never updates" failure).
func (ru *RemoteUI) maybeAnnounceArrival(ctx context.Context, clients []*ruClient) {
	ru.mu.Lock()
	ru.toolGoneStreak = 0 // tool observed present — reset the gone debounce
	ru.mu.Unlock()
	if !ru.markToolPresent() {
		return
	}
	if !ru.announceToolArrival(ctx, clients) {
		ru.mu.Lock()
		ru.toolPresent = false
		ru.mu.Unlock()
	}
}

// announceToolArrival returns false when the announce could not be delivered
// (tool id unreadable) so the caller can retry the arrival edge.
func (ru *RemoteUI) announceToolArrival(ctx context.Context, clients []*ruClient) bool {
	toolID, _ := ru.activeOvertakeToolID(0)
	if toolID == "" {
		return false
	}
	ru.mu.Lock()
	ru.toolID = toolID
	ru.mu.Unlock()
	url := ru.findModuleWebUI(toolID)
	for _, c := range clients {
		c.mu.Lock()
		c.toolSynced = false
		c.toolLastSnap = nil
		c.mu.Unlock()
		go func(c *ruClient) {
			ru.writeJSON(ctx, c, wsToolInfo{Type: "tool_info", ID: toolID})
			if url != "" {
				ru.sendCustomUI(ctx, c, 0, "tool", url)
			}
		}(c)
	}
	ru.logger.Info("overtake tool arrived — announced to Tool-tab clients", "tool", toolID)
	return true
}

// signalToolGone tells Tool-tab clients (once) that their overtake tool has
// unloaded, so the browser can clear its iframe instead of polling a dead tool
// forever. No-op until an active tool has actually been seen.
func (ru *RemoteUI) signalToolGone(ctx context.Context, clients []*ruClient) {
	ru.mu.Lock()
	was := ru.toolPresent
	ru.toolPresent = false
	ru.toolID = ""
	ru.mu.Unlock()
	if !was {
		return
	}
	for _, c := range clients {
		// Async (must not be dropped, must not stall the ticker on a wedged
		// client); per-client writeMu still serialises with in-flight writes.
		ru.writeJSONAsync(ctx, c, wsToolInfo{Type: "tool_info", ID: ""})
	}
	ru.logger.Info("overtake tool unloaded — signaled Tool-tab clients")
}

// parseRuiPoll parses the overtake tool's cheap "rev:on:tick:bpm[:devms]" poll
// digest. devms (present only while playing) is the module's free-running
// device-clock ms for the tick — forwarded so the browser can time-base
// playhead corrections independent of delivery latency.
// ruiPlayFrame builds the browser's rui_play value from a rui_poll digest.
// The 4th field is passed through whenever the digest has one: playing, it is
// the device-clock ms the browser time-bases playhead corrections on; stopped,
// it is the stop's ORDER key (later than every playing frame sent before the
// stop). Dropping it on a stop left the browser unable to order the stop, so a
// playing frame delivered after it (a stale cached snapshot) restarted the
// playhead with Move stopped.
func ruiPlayFrame(on bool, tick, bpm, devms int64) string {
	if devms > 0 {
		return fmt.Sprintf("%d:%d:%d:%d", boolToInt(on), tick, bpm, devms)
	}
	return fmt.Sprintf("%d:%d:%d", boolToInt(on), tick, bpm)
}

func parseRuiPoll(s string) (rev int64, on bool, tick int64, bpm int64, devms int64) {
	p := strings.Split(s, ":")
	if len(p) > 0 {
		rev, _ = strconv.ParseInt(p[0], 10, 64)
	}
	if len(p) > 1 {
		v, _ := strconv.Atoi(p[1])
		on = v != 0
	}
	if len(p) > 2 {
		tick, _ = strconv.ParseInt(p[2], 10, 64)
	}
	if len(p) > 3 {
		bpm, _ = strconv.ParseInt(p[3], 10, 64)
	}
	if len(p) > 4 {
		devms, _ = strconv.ParseInt(p[4], 10, 64)
	}
	return
}

func (ru *RemoteUI) handleSetMasterFxParam(ctx context.Context, c *ruClient, msg wsMessage) {
	if !ru.requireShm(ctx, c) {
		return
	}
	if msg.Key == "" {
		ru.sendError(ctx, c, "set_master_fx_param requires key")
		return
	}
	if reason := browserWriteRefusal(msg.Key); reason != "" {
		ru.logger.Warn("set_master_fx_param refused", "key", msg.Key, "reason", reason)
		ru.sendError(ctx, c, "set_master_fx_param refused: "+reason)
		return
	}
	// All master FX params go through slot 0.
	if err := ru.setParam(0, msg.Key, msg.Value); err != nil {
		ru.logger.Error("set_master_fx_param failed", "key", msg.Key, "err", err)
		ru.sendError(ctx, c, "set_master_fx_param failed: "+err.Error())
		return
	}
	// What the write moved besides its own key (a macro), as for a chain
	// position.
	if comp, ok := extrasComponentOf(msg.Key); ok && strings.HasPrefix(comp, "master_fx:") {
		ru.scheduleComponentRefetch(ctx, 0, comp)
	}
}

// slotFromMsg returns the slot number, defaulting to 0. Out-of-range slots
// clamp to 0 rather than addressing memory the host does not have — the
// mailbox accepts 0..SHADOW_CHAIN_INSTANCES-1 (8 on this host, not stock's 4).
func (ru *RemoteUI) slotFromMsg(msg wsMessage) uint8 {
	if msg.Slot != nil && *msg.Slot < maxChainSlots {
		return *msg.Slot
	}
	return 0
}

// ---------------------------------------------------------------------------
// Outbound helpers
// ---------------------------------------------------------------------------

func (ru *RemoteUI) sendSlotInfo(ctx context.Context, c *ruClient, slot uint8) {
	info := wsSlotInfo{Type: "slot_info", Slot: slot, Components: map[string]string{}}
	for _, comp := range componentPrefixes {
		modID, _ := ru.shm.GetParam(slot, comp+"_module")
		info.Components[comp] = modID
		switch comp {
		case "synth":
			info.Synth = modID
		case "fx1":
			info.FX1 = modID
		case "fx2":
			info.FX2 = modID
		case "midi_fx1":
			info.MidiFX1 = modID
		}
	}
	ru.writeJSON(ctx, c, info)
}

func (ru *RemoteUI) sendMasterFxInfo(ctx context.Context, c *ruClient) {
	info := wsMasterFxInfo{Type: "master_fx_info"}
	for _, fxSlot := range masterFxSlots {
		moduleKey := "master_fx:" + fxSlot + ":module"
		modID, _ := ru.shm.GetParam(0, moduleKey)
		switch fxSlot {
		case "fx1":
			info.FX1 = modID
		case "fx2":
			info.FX2 = modID
		case "fx3":
			info.FX3 = modID
		case "fx4":
			info.FX4 = modID
		}
	}
	ru.writeJSON(ctx, c, info)
}

func (ru *RemoteUI) sendHierarchy(ctx context.Context, c *ruClient, slot uint8, component, module string) {
	raw, ok := ru.readParam(slot, component+":ui_hierarchy", 3)
	js := json.RawMessage(`{}`)
	var probe json.RawMessage
	if raw != "" && json.Unmarshal([]byte(raw), &probe) == nil {
		js = json.RawMessage(raw)
	}
	name := ""
	if module != "" {
		name = ru.moduleDisplayName(module)
	}
	ru.writeJSON(ctx, c, wsHierarchy{Type: "hierarchy", Slot: slot, Component: component, Data: js, Module: module, Name: name, Failed: !ok})
}

func (ru *RemoteUI) sendChainParams(ctx context.Context, c *ruClient, slot uint8, component string) {
	raw, ok := ru.readParam(slot, component+":chain_params", 3)
	js := json.RawMessage(`[]`)
	var probe json.RawMessage
	if raw != "" && json.Unmarshal([]byte(raw), &probe) == nil {
		js = json.RawMessage(raw)
	}
	ru.writeJSON(ctx, c, wsChainParams{Type: "chain_params", Slot: slot, Component: component, Data: js, Failed: !ok})
}

// isChainComponent: a position of a slot's own chain, which the host answers
// "<comp>_module" for (a Move bus's move_fx:… blocks are addressed otherwise).
func isChainComponent(comp string) bool {
	for _, p := range componentPrefixes {
		if comp == p {
			return true
		}
	}
	return false
}

// readParam reads a key, retrying ONLY when the channel failed (busy, or no
// response in time) — never when the host answered. An empty value, or the
// host's "no such key", IS the answer; retrying it repeated the answer at
// ~0.3 s a time. ok=false: every attempt failed, so the value is unknown —
// not empty.
func (ru *RemoteUI) readParam(slot uint8, key string, maxRetries int) (string, bool) {
	for i := 0; i < maxRetries; i++ {
		raw, err := ru.shm.GetParam(slot, key)
		if err == nil {
			return raw, true
		}
		if errors.Is(err, errParamRefused) {
			return "", true
		}
		if i < maxRetries-1 {
			ru.logger.Debug("getParam retry", "slot", slot, "key", key, "attempt", i+1, "err", err)
			time.Sleep(100 * time.Millisecond)
		}
	}
	ru.logger.Debug("getParam failed after retries", "slot", slot, "key", key)
	return "", false
}

// getParamWithRetry is readParam for callers that only want the value.
func (ru *RemoteUI) getParamWithRetry(slot uint8, key string, maxRetries int) string {
	raw, _ := ru.readParam(slot, key, maxRetries)
	return raw
}

// moduleCategoryDirs lists the subdirectories under modules/ to search: the
// bare modules/ root (built-ins) and every directory a module can be installed
// into. findModuleDir, findModuleWebUI and moduleDisplayName all read it, so a
// module installed under utilities/ or other/ (component_type "utility", or
// one the installer does not know) has its panel, its assets and its name
// found like any other.
var moduleCategoryDirs = []string{"", "sound_generators", "audio_fx", "midi_fx", "utilities", "overtake", "tools", "other"}

// isBusInsertComponent: an insert block of a bus rather than a chain
// position — a Move track's "move_fx:<1-4>:fx<1-4>" or the master bus's
// "master_fx:fx<1-4>". These are addressed on position 0, by their own prefix,
// and answer "<comp>:module" (a dsp path) instead of "<comp>_module".
func isBusInsertComponent(comp string) bool {
	rest := comp
	switch {
	case strings.HasPrefix(rest, "move_fx:"):
		rest = rest[len("move_fx:"):]
		if len(rest) < 2 || rest[0] < '1' || rest[0] > '4' || rest[1] != ':' {
			return false
		}
		rest = rest[2:]
	case strings.HasPrefix(rest, "master_fx:"):
		rest = rest[len("master_fx:"):]
	default:
		return false
	}
	return len(rest) == 3 && rest[:2] == "fx" && rest[2] >= '1' && rest[2] <= '4'
}

// componentModule reads which module is loaded at a component, as a module id.
// ok=false: the read never got an answer, so the position is unknown — not
// empty.
func (ru *RemoteUI) componentModule(slot uint8, comp string) (string, bool) {
	if isBusInsertComponent(comp) {
		v, ok := ru.readParam(slot, comp+":module", 2)
		return masterFxModuleID(v), ok
	}
	return ru.readParam(slot, comp+"_module", 2)
}

// masterFxModuleID turns what the shim stores for a bus insert position (the
// master bus, a Move track's insert) into a module id.
//
// A chain slot's "<comp>_module" holds an id ("4k-eq"), but a bus position is
// loaded by PATH and reading its key back returns that path. So the same
// module is "4k-eq" on a track and ".../modules/audio_fx/4k-eq/4k-eq.so" on
// the master bus, which is why findModuleWebUI found no panel there.
//
// The id is the directory the dsp lives in, which is how every module is laid
// out. A value with no separator is passed through unchanged, so this keeps
// working if the shim ever stores an id.
func masterFxModuleID(v string) string {
	if v == "" || !strings.ContainsAny(v, "/") {
		return v
	}
	return filepath.Base(filepath.Dir(v))
}

// findModuleWebUI checks if a module has a web_ui.html file and returns its
// URL path (e.g. "/api/remote-ui/module-assets/braids/web_ui.html"), or "".
func (ru *RemoteUI) findModuleWebUI(moduleID string) string {
	if ru.basePath == "" || moduleID == "" {
		return ""
	}
	for _, cat := range moduleCategoryDirs {
		candidate := filepath.Join(ru.basePath, "modules", cat, moduleID, "web_ui.html")
		if _, err := os.Stat(candidate); err == nil {
			return "/api/remote-ui/module-assets/" + moduleID + "/web_ui.html"
		}
	}
	return ""
}

// sendCustomUI notifies a client that a module has a custom web UI.
func (ru *RemoteUI) sendCustomUI(ctx context.Context, c *ruClient, slot uint8, component, url string) {
	ru.writeJSON(ctx, c, wsCustomUI{Type: "custom_ui", Slot: slot, Component: component, URL: url})
}

func (ru *RemoteUI) sendError(ctx context.Context, c *ruClient, message string) {
	ru.writeJSON(ctx, c, wsError{Type: "error", Message: message})
}

func (ru *RemoteUI) writeJSON(ctx context.Context, c *ruClient, v any) {
	c.writeMu.Lock()
	defer c.writeMu.Unlock()
	ctx, cancel := context.WithTimeout(ctx, 5*time.Second)
	defer cancel()
	if err := wsjson.Write(ctx, c.conn, v); err != nil {
		ru.writeFailed(c, err)
	}
}

// writeFailed: a failed write has closed the socket (the websocket library
// closes on a write error or timeout). Logged once per client at Info — the
// close that follows reads only "use of closed network connection".
func (ru *RemoteUI) writeFailed(c *ruClient, err error) {
	if c.gone != nil && c.gone.Err() == nil {
		ru.logger.Info("ws write failed", "err", err, "after", time.Since(c.opened).Round(time.Millisecond))
		c.markGone()
		return
	}
	ru.logger.Debug("ws write failed", "err", err)
}

// writeJSONTry dispatches the write in its own goroutine if no write to this
// client is already in flight, and reports false (dropped) otherwise. Used by
// the periodic fan-out loops (tool ticker, notify drain, backstop): every
// update they push is an ABSOLUTE value, so dropping one while the previous
// write is still stuck is correct — the caller skips its cursor update and the
// next tick re-pushes. A wedged client can neither stall the calling loop nor
// accumulate blocked goroutines (at most one in flight per client).
func (ru *RemoteUI) writeJSONTry(ctx context.Context, c *ruClient, v any) bool {
	if !c.writeMu.TryLock() {
		return false
	}
	go func() {
		defer c.writeMu.Unlock()
		wctx, cancel := context.WithTimeout(ctx, 5*time.Second)
		defer cancel()
		if err := wsjson.Write(wctx, c.conn, v); err != nil {
			ru.writeFailed(c, err)
		}
	}()
	return true
}

// writeJSONAsync queues the write in its own goroutine (serialised per client
// by writeMu). For one-shot messages that must not be dropped (tool_info) but
// must not stall the calling loop either.
func (ru *RemoteUI) writeJSONAsync(ctx context.Context, c *ruClient, v any) {
	go ru.writeJSON(ctx, c, v)
}

// ---------------------------------------------------------------------------
// Poll loop — fetches params for subscribed slots and pushes diffs
// ---------------------------------------------------------------------------

// notifyLoop reads the param change notify ring from the shim and pushes
// updates to subscribed WebSocket clients. Runs at ~5ms interval for
// near-instant hardware knob → browser updates.
func (ru *RemoteUI) notifyLoop(ctx context.Context) {
	ticker := time.NewTicker(5 * time.Millisecond)
	defer ticker.Stop()

	// When a component's preset (list_param) changes, the notify ring only
	// carries the numeric index — not the new preset's param VALUES or its name
	// string. So we re-push that component's full state (+ preset-browser
	// params). Throttled per slot (leading edge fires immediately; trailing
	// change still lands after the throttle) so quick preset scrolling doesn't
	// flood the shared param channel and stall sync.
	const presetResendThrottle = 120 * time.Millisecond
	lastResend := make(map[uint8]time.Time)
	pendingResend := make(map[uint8]map[string]bool) // slot -> comp -> needs full re-send
	lastPreset := make(map[uint8]map[string]string)  // slot -> comp -> last preset value seen
	// Master FX lives at slot 0 but is delivered to a separate subscription
	// (masterFxSub), so it gets its own pending set + throttle keyed by comp
	// ("master_fx:fxN") rather than sharing the chain-slot maps above.
	var lastResendMasterFx time.Time
	pendingMasterFxResend := make(map[string]bool) // comp -> needs full re-send
	// A change to ANY of a component's params can move its derived extra keys,
	// and no write ever names those — see pushExtraKeys. Collected here and
	// flushed on their own throttle, because they are what a module's own
	// panel draws with.
	pendingExtras := make(map[uint8]map[string]bool) // slot -> comp -> extras stale

	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}

		ring := ru.ensureNotifyRing()
		if ring == nil {
			continue
		}

		changes := ring.Drain()
		if len(changes) == 0 && len(pendingResend) == 0 && len(pendingMasterFxResend) == 0 &&
			len(pendingExtras) == 0 {
			continue
		}

		// Snapshot subscribers once per active tick.
		ru.mu.Lock()
		clients := make([]*ruClient, 0, len(ru.clients))
		for c := range ru.clients {
			clients = append(clients, c)
		}
		ru.mu.Unlock()

		if len(changes) > 0 {
			// Group changes by slot, splitting master FX keys (slot 0,
			// "master_fx:" prefix) into their own bucket so master-FX-only
			// subscribers receive them without needing a slot 0 subscription.
			slotChanges := make(map[uint8]map[string]string)
			masterFxChanges := make(map[string]string)
			// Mixer surface: every strip change (device knob turn, another
			// browser's fader) re-shaped to the wire namespace and fanned out
			// to mixer subscribers — this is the whole device→browser mixer
			// sync path; the host already fires on_param_changed on every set.
			mixerChanges := make(map[string]string)
			for _, c := range changes {
				one := make(map[string]string, 1)
				if mixerShmToWireAll(c.Slot, c.Key, c.Value, one) {
					ru.mixerNoteComp(one)
					for wire, v := range one {
						mixerChanges[wire] = v
						// an instrument change carries its display name too, as
						// the subscribe seed does
						if strings.HasSuffix(wire, ":synth_module") {
							name := ""
							if v != "" {
								name = ru.moduleDisplayName(v)
							}
							mixerChanges[strings.TrimSuffix(wire, "synth_module")+"synth_name"] = name
						}
					}
				}
				if c.Slot == 0 && c.Key == overtakeParamPrefix+"rui_poll" {
					// F4 push: the shim probes the overtake tool's rui_poll
					// digest and pushes changes here. Don't forward raw —
					// kick the tool ticker (sole driver of tool cursors)
					// with the digest; replace any pending kick with the
					// newer one.
					ru.mu.Lock()
					ru.lastToolNotify = time.Now()
					ru.mu.Unlock()
					select {
					case ru.toolKick <- c.Value:
					default:
						select {
						case <-ru.toolKick:
						default:
						}
						select {
						case ru.toolKick <- c.Value:
						default:
						}
					}
					continue
				}
				if c.Slot == 0 && strings.HasPrefix(c.Key, "master_fx:") {
					masterFxChanges[c.Key] = c.Value
					if comp, ok := extrasComponentOf(c.Key); ok {
						if pendingExtras[0] == nil {
							pendingExtras[0] = make(map[string]bool)
						}
						pendingExtras[0][comp] = true
					}
					// A device-initiated master-FX preset load reshuffles every
					// param internally; the notify ring carries only the index,
					// so mark the comp ("master_fx:fxN") for a full re-send.
					if i := strings.LastIndex(c.Key, ":"); i >= 0 && c.Key[i+1:] == "preset" {
						pendingMasterFxResend[c.Key[:i]] = true
					}
					continue
				}
				m, ok := slotChanges[c.Slot]
				if !ok {
					m = make(map[string]string)
					slotChanges[c.Slot] = m
				}
				m[c.Key] = c.Value
				if comp, ok := extrasComponentOf(c.Key); ok {
					if pendingExtras[c.Slot] == nil {
						pendingExtras[c.Slot] = make(map[string]bool)
					}
					pendingExtras[c.Slot][comp] = true
				}
				if i := strings.LastIndex(c.Key, ":"); i >= 0 && c.Key[i+1:] == "preset" {
					// Only re-push full state when the preset VALUE actually
					// changed. Some modules (e.g. jv880) re-assert preset on the
					// notify ring without a real change; without this guard each
					// such notification triggers a full N-param re-fetch, which
					// floods the channel and makes sync feel inconsistent.
					comp := c.Key[:i]
					if lastPreset[c.Slot] == nil {
						lastPreset[c.Slot] = make(map[string]string)
					}
					if prev, seen := lastPreset[c.Slot][comp]; !seen || prev != c.Value {
						lastPreset[c.Slot][comp] = c.Value
						if pendingResend[c.Slot] == nil {
							pendingResend[c.Slot] = make(map[string]bool)
						}
						pendingResend[c.Slot][comp] = true
					}
				}
			}

			// Non-blocking dispatch (writeJSONTry): these are absolute values
			// re-pushed on every change, so dropping one for a client whose
			// previous write is still in flight is safe — and one wedged
			// client can no longer stall this 5ms drain loop for up to the
			// write timeout (which overflowed the 64-entry shim ring and
			// dropped everyone's live knob updates).
			for slot, params := range slotChanges {
				update := wsParamUpdate{Type: "param_update", Slot: slot, Params: params}
				for _, c := range clients {
					c.mu.Lock()
					subscribed := c.subs[slot]
					c.mu.Unlock()
					if subscribed {
						ru.writeJSONTry(ctx, c, update)
					}
				}
			}

			if len(masterFxChanges) > 0 {
				update := wsParamUpdate{Type: "param_update", Slot: 0, Params: masterFxChanges}
				for _, c := range clients {
					c.mu.Lock()
					subscribed := c.masterFxSub
					c.mu.Unlock()
					if subscribed {
						ru.writeJSONTry(ctx, c, update)
					}
				}
			}

			if len(mixerChanges) > 0 {
				update := wsParamUpdate{Type: "param_update", Slot: 0, Params: mixerChanges}
				for _, c := range clients {
					c.mu.Lock()
					subscribed := c.mixerSub
					c.mu.Unlock()
					if subscribed {
						ru.writeJSONTry(ctx, c, update)
					}
				}
			}
		}

		// Flush the derived values. Cheap (one read per declared extra key, and
		// most components declare none), so this runs on its own short throttle
		// rather than sharing the preset re-send's.
		if len(pendingExtras) > 0 {
			for slot, comps := range pendingExtras {
				for comp := range comps {
					subs := ru.componentWatchers(slot, comp)
					if len(subs) == 0 {
						delete(comps, comp)
						continue // nobody is looking: never touch the param channel
					}
					// The gate is shared with the heartbeat, so the two never
					// have a push of the same component in flight at once. A
					// component still inside the throttle stays pending and
					// goes on a later drain.
					if !ru.extrasGate(slot, comp, extrasRefreshThrottle) {
						continue
					}
					delete(comps, comp)
					go ru.pushExtraKeys(ctx, slot, comp, subs)
				}
				if len(comps) == 0 {
					delete(pendingExtras, slot)
				}
			}
		}

		// Flush throttled full-state re-sends for components whose preset
		// changed. sendInitialParamValues pushes name/count + every value, so
		// the browser's knobs/sliders catch up to the new preset.
		//
		// The send is offloaded to a goroutine: for a param-heavy module
		// without the :state fast path, sendInitialParamValues sleeps ~20ms
		// per 8 params (hundreds of ms total). Running it inline would block
		// this 5ms drain loop, overflowing the 64-entry shim ring and dropping
		// live knob updates. The throttle keys off dispatch time (lastResend
		// set before launch), so rapid preset scrolling still coalesces.
		if len(pendingResend) > 0 {
			now := time.Now()
			for slot, comps := range pendingResend {
				if now.Sub(lastResend[slot]) < presetResendThrottle {
					continue
				}
				lastResend[slot] = now
				delete(pendingResend, slot)
				// Coalesce the re-fetch: snapshot subscribers + comps, then read
				// shm once per comp and fan out to all of them (cdbc123d), while
				// keeping upstream's goroutine offload so the 5ms drain loop never
				// blocks on a param-heavy module's sendInitialParamValues.
				subs := ru.subscribedClients(slot)
				compList := make([]string, 0, len(comps))
				for comp := range comps {
					compList = append(compList, comp)
				}
				go func(slot uint8, comps []string, subs []*ruClient) {
					for _, comp := range comps {
						ru.broadcastInitialParamValues(ctx, slot, comp, subs)
					}
				}(slot, compList, subs)
			}
		}

		// Same treatment for master-FX preset changes, delivered to the
		// separate master-FX subscription and throttled independently.
		if len(pendingMasterFxResend) > 0 {
			now := time.Now()
			if now.Sub(lastResendMasterFx) >= presetResendThrottle {
				lastResendMasterFx = now
				compList := make([]string, 0, len(pendingMasterFxResend))
				for comp := range pendingMasterFxResend {
					compList = append(compList, comp)
				}
				pendingMasterFxResend = make(map[string]bool)
				go func(comps []string) {
					for _, comp := range comps {
						for _, c := range ru.masterFxSubscribedClients() {
							ru.sendInitialParamValues(ctx, c, 0, comp)
						}
					}
				}(compList)
			}
		}
	}
}

// ensureNotifyRing attempts to open the notify ring if not yet connected.
func (ru *RemoteUI) ensureNotifyRing() *ShmWebParamNotifyRing {
	if ru.notifyRing != nil {
		return ru.notifyRing
	}
	ring := OpenShmWebParamNotifyRing()
	if ring != nil {
		ru.notifyRing = ring
		ru.logger.Info("web param notify ring: connected (lazy)")
	}
	return ru.notifyRing
}

func (ru *RemoteUI) pollLoop(ctx context.Context) {
	// Slow poll — only checks module/hierarchy changes, NOT individual params.
	// Param values come via the notify ring (notifyLoop at 5ms).
	ticker := time.NewTicker(2 * time.Second)
	defer ticker.Stop()

	caches := make(map[uint8]*slotCache) // slot -> cache
	var masterFxCache *slotCache

	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}

		// Try to connect shared memory if not yet available.
		if ru.ensureShm() == nil {
			continue
		}

		// Determine which slots have at least one subscriber.
		activeSlots, hasMasterFxSubs := ru.activeSlotsAndMasterFx()

		for _, slot := range activeSlots {
			cache, ok := caches[slot]
			if !ok {
				cache = &slotCache{
					params:      make(map[string]string),
					hierarchies: make(map[string]string),
					modules:     make(map[string]string),
				}
				caches[slot] = cache
			}
			ru.pollSlot(ctx, slot, cache)
		}

		if hasMasterFxSubs {
			if masterFxCache == nil {
				masterFxCache = &slotCache{
					params:      make(map[string]string),
					hierarchies: make(map[string]string),
					modules:     make(map[string]string),
				}
			}
			ru.pollMasterFx(ctx, masterFxCache)
		}
	}
}

// activeSlotsAndMasterFx returns a deduplicated list of slots with subscribers
// and whether any client is subscribed to master FX.
func (ru *RemoteUI) activeSlotsAndMasterFx() ([]uint8, bool) {
	ru.mu.Lock()
	defer ru.mu.Unlock()

	seen := make(map[uint8]bool)
	hasMasterFx := false
	for c := range ru.clients {
		c.mu.Lock()
		for s := range c.subs {
			seen[s] = true
		}
		if c.masterFxSub {
			hasMasterFx = true
		}
		c.mu.Unlock()
	}

	slots := make([]uint8, 0, len(seen))
	for s := range seen {
		slots = append(slots, s)
	}
	return slots, hasMasterFx
}

// pollSlot checks for module/hierarchy changes only (infrequent).
// Param value updates come via the notify ring — NO per-param polling here,
// which was starving shadow_ui.js of the shared param channel.
func (ru *RemoteUI) pollSlot(ctx context.Context, slot uint8, cache *slotCache) {
	for _, comp := range componentPrefixes {
		// Check if this component is loaded (1 shm read per component).
		modID, ok, err := ru.shm.TryGetParam(slot, comp+"_module")
		if !ok || err != nil {
			continue // mutex busy or shm error — skip this tick, don't change state
		}

		// Detect module change (loaded/unloaded/swapped).
		if prev, ok := cache.modules[comp]; !ok || prev != modID {
			cache.modules[comp] = modID
			// A different module declares different extra keys — the one
			// event that can make the cached list wrong.
			ru.invalidateExtraKeys(slot, comp)
			ru.broadcastSlotInfo(ctx, slot)
			if modID != "" {
				if url := ru.findModuleWebUI(modID); url != "" {
					ru.broadcastCustomUI(ctx, slot, comp, url)
				}
				ru.broadcastHierarchy(ctx, slot, comp)
				ru.broadcastChainParams(ctx, slot, comp)
			}
		}

		if modID == "" {
			continue
		}

		// Detect hierarchy changes (dynamic modules like JV-880).
		hierJSON, ok, _ := ru.shm.TryGetParam(slot, comp+":ui_hierarchy")
		if ok && hierJSON != "" {
			if prev, exists := cache.hierarchies[comp]; !exists || prev != hierJSON {
				cache.hierarchies[comp] = hierJSON
				ru.broadcastHierarchy(ctx, slot, comp)
			}
		}
	}

	// What is loaded, for the extras heartbeat. A component this tick could
	// not read keeps its cached state, as above.
	var loaded []string
	for _, comp := range componentPrefixes {
		if cache.modules[comp] != "" {
			loaded = append(loaded, comp)
		}
	}
	ru.setSlotLoaded(slot, loaded)
}

// broadcastSlotInfo sends slot_info to all subscribers of a slot.
func (ru *RemoteUI) broadcastSlotInfo(ctx context.Context, slot uint8) {
	for _, c := range ru.subscribedClients(slot) {
		ru.sendSlotInfo(ctx, c, slot)
	}
}

// broadcastHierarchy sends hierarchy for a component to all subscribers of a slot.
func (ru *RemoteUI) broadcastHierarchy(ctx context.Context, slot uint8, component string) {
	for _, c := range ru.subscribedClients(slot) {
		ru.sendHierarchy(ctx, c, slot, component, "")
	}
}

// broadcastCustomUI sends custom_ui to all subscribers of a slot.
func (ru *RemoteUI) broadcastCustomUI(ctx context.Context, slot uint8, component, url string) {
	for _, c := range ru.subscribedClients(slot) {
		ru.sendCustomUI(ctx, c, slot, component, url)
	}
}

// broadcastChainParams sends chain_params for a component to all subscribers of a slot.
func (ru *RemoteUI) broadcastChainParams(ctx context.Context, slot uint8, component string) {
	for _, c := range ru.subscribedClients(slot) {
		ru.sendChainParams(ctx, c, slot, component)
	}
}

// pollMasterFx checks for module/hierarchy changes only (no per-param polling).
func (ru *RemoteUI) pollMasterFx(ctx context.Context, cache *slotCache) {
	for _, fxSlot := range masterFxSlots {
		compName := "master_fx:" + fxSlot
		moduleKey := "master_fx:" + fxSlot + ":module"

		modID, ok, err := ru.shm.TryGetParam(0, moduleKey)
		if !ok || err != nil {
			// Mutex busy or a transient shm read error (e.g. shadow_param
			// timeout under load). TryGetParam returns ("", true, err) in the
			// error case — without this guard an empty modID is mistaken for a
			// module unload and we broadcast "no effects loaded", then restore
			// it the next tick (visible flicker). Mirrors pollSlot. Skip tick.
			continue
		}

		ru.setMasterFxLoaded(compName, modID != "")

		// Detect module change.
		if prev, exists := cache.modules[fxSlot]; !exists || prev != modID {
			cache.modules[fxSlot] = modID
			// the declared extra keys belonged to the previous module
			ru.invalidateExtraKeys(0, compName)
			ru.broadcastMasterFxInfo(ctx)
			if modID != "" {
				// Swapping the module swaps its panel; sent BEFORE the
				// hierarchy so a position that gains one does not paint
				// generated rows first.
				if url := ru.findModuleWebUI(masterFxModuleID(modID)); url != "" {
					ru.broadcastMasterFxCustomUI(ctx, compName, url)
				}
				ru.broadcastMasterFxHierarchy(ctx, compName)
				ru.broadcastMasterFxChainParams(ctx, compName)
			}
		}

		if modID == "" {
			continue
		}

		// Detect hierarchy changes.
		hierJSON, ok, _ := ru.shm.TryGetParam(0, compName+":ui_hierarchy")
		if ok && hierJSON != "" {
			if prev, exists := cache.hierarchies[fxSlot]; !exists || prev != hierJSON {
				cache.hierarchies[fxSlot] = hierJSON
				ru.broadcastMasterFxHierarchy(ctx, compName)
			}
		}
	}
}

func (ru *RemoteUI) broadcastMasterFxInfo(ctx context.Context) {
	for _, c := range ru.masterFxSubscribedClients() {
		ru.sendMasterFxInfo(ctx, c)
	}
}

// broadcastMasterFxCustomUI tells every Master FX subscriber that a position
// has a custom panel. Separate from broadcastCustomUI, which addresses slot
// subscribers: a client can follow the master bus without any chain slot.
func (ru *RemoteUI) broadcastMasterFxCustomUI(ctx context.Context, compName, url string) {
	for _, c := range ru.masterFxSubscribedClients() {
		ru.sendCustomUI(ctx, c, 0, compName, url)
	}
}

func (ru *RemoteUI) broadcastMasterFxHierarchy(ctx context.Context, compName string) {
	for _, c := range ru.masterFxSubscribedClients() {
		ru.sendHierarchy(ctx, c, 0, compName, "")
	}
}

func (ru *RemoteUI) broadcastMasterFxChainParams(ctx context.Context, compName string) {
	for _, c := range ru.masterFxSubscribedClients() {
		ru.sendChainParams(ctx, c, 0, compName)
	}
}

// masterFxSubscribedClients returns all clients subscribed to master FX.
func (ru *RemoteUI) masterFxSubscribedClients() []*ruClient {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	var out []*ruClient
	for c := range ru.clients {
		c.mu.Lock()
		sub := c.masterFxSub
		c.mu.Unlock()
		if sub {
			out = append(out, c)
		}
	}
	return out
}

// subscribedClients returns all clients subscribed to a given slot.
func (ru *RemoteUI) subscribedClients(slot uint8) []*ruClient {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	var out []*ruClient
	for c := range ru.clients {
		c.mu.Lock()
		sub := c.subs[slot]
		c.mu.Unlock()
		if sub {
			out = append(out, c)
		}
	}
	return out
}

func (ru *RemoteUI) subscribedToolClients() []*ruClient {
	ru.mu.Lock()
	defer ru.mu.Unlock()
	var out []*ruClient
	for c := range ru.clients {
		c.mu.Lock()
		sub := c.toolSub
		c.mu.Unlock()
		if sub {
			out = append(out, c)
		}
	}
	return out
}

// handleSurface: the Screen view's gestures, as the Move's own controls would
// send them (shmsurface.go). Each [status, d1, d2] must be a gesture the
// surface can make; a message carrying any other is refused whole, so a
// half-applied gesture (the jog held, the step never pressed) cannot happen.
func (ru *RemoteUI) handleSurface(ctx context.Context, c *ruClient, msg wsMessage) {
	if !c.surfaceOK {
		ru.sendError(ctx, c, "surface: only the manager's own pages may press the Move")
		return
	}
	if len(msg.Pkts) == 0 || len(msg.Pkts) > 64 {
		ru.sendError(ctx, c, "surface: 1-64 packets")
		return
	}
	pkts := make([][4]byte, 0, len(msg.Pkts))
	for _, m := range msg.Pkts {
		p, ok := surfacePacket(m)
		if !ok {
			ru.sendError(ctx, c, "surface: not a gesture the Move's surface makes")
			return
		}
		pkts = append(pkts, p)
	}
	for _, p := range pkts {
		c.held.note(p)
	}
	if err := ru.surface.push(pkts); err != nil {
		ru.sendError(ctx, c, "surface: "+err.Error())
	}
}
