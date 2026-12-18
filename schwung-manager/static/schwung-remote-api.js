/* ================================================================
   schwung-remote-api.js
   Include this in your module's web_ui.html to communicate with
   the Schwung Remote UI host page.

   Two transports, selected automatically:
     - Iframe mode (default): embedded in the manager's Remote UI page,
       talks to the parent frame via postMessage.
     - Standalone mode: when the page is popped out into its own window
       (opened with ?schwungStandalone=1&slot=N, i.e. a top-level window
       with no manager parent), it opens its own /ws/remote-ui WebSocket
       and talks to the device directly — independent of the manager tab.

   The public API is identical in both modes:
     <script src="/static/schwung-remote-api.js"></script>
     <script>
       schwungRemote.onParamChange(function(params) {
         console.log("params changed", params);
       });
       schwungRemote.getParam("synth:cutoff").then(function(val) {
         console.log("cutoff =", val);
       });
       schwungRemote.setParam("synth:cutoff", "0.75");
     </script>
   ================================================================ */

(function () {
    "use strict";

    // Standalone (popped-out) when this page is top-level rather than embedded
    // in the manager's iframe. The explicit query flag is the reliable signal
    // (and carries the slot); window.top === window.self is the fallback.
    var query = new URLSearchParams(window.location.search);
    var standalone = query.get("schwungStandalone") === "1" || window.top === window.self;
    // Which chain component this page edits. The host page appends it to the
    // panel's URL — an effect's page is opened with ?component=fx1..fx4 (or
    // midi_fx1, a bus insert such as master_fx:fx1) — so the page addresses
    // the right parameter prefix. Defaults to synth for pages predating it.
    var component = query.get("component") || "synth";

    // Tell the page we are embedded in how tall this page actually is, so its
    // frame can be sized to the content instead of to a guess (60vh). Every
    // embedded module gets this without opting in — the alternative is each
    // module posting its own height, which means the ones that never do stay
    // cropped. Runs whenever the page is FRAMED, whichever transport it uses:
    // dAVEBOx's Sound view embeds a panel on its own connection
    // (?schwungStandalone=1), and that frame needs the height as much as one
    // bridged through the parent. A popped-out window is not framed and
    // reports nothing.
    //
    // MEASURE THE BODY, NOT documentElement. documentElement.scrollHeight is
    // never LESS than the viewport it is in — the frame — so once the parent
    // sizes the frame, that height is measured and reported straight back and
    // can only ratchet up. The body grows with content and can be shorter than
    // its container. Body margins are added back because the rect excludes
    // them; documentElement remains the fallback for a body that measures
    // nothing (everything absolutely positioned). Rounded up, because a
    // fractional height the parent floors reintroduces a 1px scrollbar, which
    // changes the width, which can change the height — a loop that never
    // settles.
    function reportHeightToParent() {
        var lastHeight = 0;
        function contentHeight() {
            var b = document.body;
            if (!b) return document.documentElement.scrollHeight;
            var h = b.scrollHeight;
            if (!h) return document.documentElement.scrollHeight;
            var cs = window.getComputedStyle ? window.getComputedStyle(b) : null;
            if (cs) {
                h += (parseFloat(cs.marginTop) || 0) + (parseFloat(cs.marginBottom) || 0);
            }
            return h;
        }
        function reportHeight() {
            var h = Math.ceil(contentHeight());
            if (!h || Math.abs(h - lastHeight) < 2) return;
            lastHeight = h;
            window.parent.postMessage({ type: "height", height: h }, "*");
        }
        if (typeof ResizeObserver === "function") {
            // The BODY is what changes with content; documentElement only
            // changes when the frame does, which caused the ratchet above.
            var ro = new ResizeObserver(reportHeight);
            ro.observe(document.documentElement);
            if (document.body) ro.observe(document.body);
            else window.addEventListener("DOMContentLoaded", function () {
                if (document.body) ro.observe(document.body);
            });
        } else {
            window.addEventListener("resize", reportHeight);
        }
        window.addEventListener("load", reportHeight);
        // Fonts and late layout land after load; a few cheap re-checks cost
        // nothing and save a permanently short frame.
        setTimeout(reportHeight, 100);
        setTimeout(reportHeight, 600);
    }
    if (window.parent && window.parent !== window) reportHeightToParent();

    if (!standalone) {
        // ----------------------------------------------------------------
        // Iframe mode — bridge to the manager parent page via postMessage.
        // ----------------------------------------------------------------
        var reqCounter = 0;

        function makeId() {
            return "req_" + (++reqCounter) + "_" + Date.now();
        }

        function requestFromParent(msg) {
            return new Promise(function (resolve) {
                var id = makeId();
                msg.id = id;

                function handler(e) {
                    if (e.data && e.data.id === id) {
                        window.removeEventListener("message", handler);
                        resolve(e.data);
                    }
                }

                window.addEventListener("message", handler);
                window.parent.postMessage(msg, "*");
            });
        }

        window.schwungRemote = {
            /** Chain component this page drives ("synth", "fx1", …). */
            component: component,
            /**
             * Get the current value of a parameter.
             * @param {string} key - Parameter key, e.g. "synth:cutoff"
             * @returns {Promise<string>} The parameter value
             */
            getParam: function (key) {
                return requestFromParent({ type: "getParam", key: key }).then(function (resp) {
                    return resp.value;
                });
            },

            /**
             * Set a parameter value.
             * @param {string} key - Parameter key, e.g. "synth:cutoff"
             * @param {string|number} value - New value
             */
            setParam: function (key, value) {
                window.parent.postMessage({ type: "setParam", key: key, value: String(value) }, "*");
            },

            /**
             * Register a callback for parameter value changes.
             * @param {function} callback - Called with an object of {key: value} pairs
             */
            onParamChange: function (callback) {
                window.addEventListener("message", function (e) {
                    if (e.data && e.data.type === "paramUpdate") {
                        callback(e.data.params);
                    }
                });
                // Tell the parent to start forwarding param updates.
                window.parent.postMessage({ type: "subscribe" }, "*");
            },

            /**
             * Get the synth module's UI hierarchy.
             * @returns {Promise<object>} The hierarchy data
             */
            getHierarchy: function () {
                return requestFromParent({ type: "getHierarchy" }).then(function (resp) {
                    return resp.data;
                });
            },

            /**
             * Get the synth module's chain_params metadata.
             * @returns {Promise<Array>} The chain_params array
             */
            getChainParams: function () {
                return requestFromParent({ type: "getChainParams" }).then(function (resp) {
                    return resp.data;
                });
            },

            /**
             * Ask the parent to re-fetch the current view's params from the
             * device and re-push them. Used by modules whose device-side state
             * changes without a notify (e.g. overtake tools polling for the
             * playhead / external edits). Params arrive via onParamChange.
             */
            resubscribe: function () {
                window.parent.postMessage({ type: "resubscribe" }, "*");
            },

            // In an iframe the parent owns the socket; report a steady "open"
            // so status-aware apps don't render a false disconnect pill.
            onStatus: function (cb) {
                try { cb({ state: "open", toolId: null }); } catch (e) { /* ignore */ }
            }
        };
        return;
    }

    // --------------------------------------------------------------------
    // Standalone mode — own WebSocket connection to /ws/remote-ui.
    // --------------------------------------------------------------------
    var slot = parseInt(query.get("slot"), 10);
    if (isNaN(slot)) slot = 0;
    // Overtake-tool pop-out: use the tool channel (subscribe_tool / refetch_tool)
    // and route sets on slot 0 (the manager dispatches by the overtake_dsp: key
    // prefix), rather than a per-slot subscribe.
    var isTool = query.get("tool") === "1";
    // Master FX pop-out: subscribe_master_fx, and writes go through
    // set_master_fx_param — the key already carries its "master_fx:fxN:"
    // prefix, so there is no slot to address.
    var isMasterFx = query.get("master_fx") === "1";

    // Compression is turned off for iPhone and iPad: there the socket failed
    // every few seconds while desktop browsers held it. iPadOS reports itself as
    // a Mac, so touch support tells the two apart. ?deflate=0 / ?deflate=1 on the
    // page overrides the choice, for comparing the two on one device.
    var deflate = query.get("deflate");
    if (deflate !== "0" && deflate !== "1") {
        var appleTouch = /iPhone|iPad|iPod/.test(navigator.userAgent) ||
            (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
        deflate = appleTouch ? "0" : "1";
    }
    var wsUrl = (window.location.protocol === "https:" ? "wss://" : "ws://") +
        window.location.host + "/ws/remote-ui" + (deflate === "0" ? "?deflate=0" : "");

    // An effect's page is opened with ?component=fx1..fx4 (or midi_fx1) beside
    // slot=N — the same module can sit in any position — and its structure
    // (hierarchy, chain_params) is THAT component's (see `component` above).
    // Without it, an effect panel was handed the instrument's chain_params,
    // found none of its own keys and treated every knob as 0..1.
    // A page opened FOR one component (?component=) subscribes to that one
    // only: the server then reads just its values, not every module on the
    // slot. Without the query it is the whole slot, as before.
    var subscribeMsg = isMasterFx ? { type: "subscribe_master_fx" }
        : query.get("component")
        ? { type: "subscribe", slot: slot, component: component }
        : { type: "subscribe", slot: slot };

    var cache = {};               // key -> last known value (mirrors parent cache)
    var listeners = [];           // onParamChange callbacks
    var hierarchyData = null, hierarchyWaiters = [];
    var chainParamsData = null, chainParamsWaiters = [];
    var ws = null;
    var reconnectDelay = 1000;    // exponential backoff, capped
    var RECONNECT_MAX = 10000;

    // Connection/tool status for the app's pill: state is "open"/"closed";
    // toolId "" means the manager answered but no dAVEBOx session is running
    // (a real state under SA — session exited, manager still up), null means
    // not yet known.
    var status = { state: "closed", toolId: null };
    var wantMixer = false; // subscribeMixer() called — re-subscribed on every reconnect
    var listenedSlot = null; // listenSlot() position — re-listened on every reconnect
    var statusListeners = [];
    function emitStatus() {
        for (var i = 0; i < statusListeners.length; i++) {
            try { statusListeners[i](status); } catch (e) { /* keep alive */ }
        }
    }

    function copyCache() {
        var out = {};
        for (var k in cache) {
            if (Object.prototype.hasOwnProperty.call(cache, k)) out[k] = cache[k];
        }
        return out;
    }

    function emit(params, msgSlot) {
        for (var i = 0; i < listeners.length; i++) {
            // Second arg (the message's slot) is additive — existing
            // single-arg listeners are unaffected.
            try { listeners[i](params, msgSlot); } catch (e) { /* keep other listeners alive */ }
        }
    }

    // Component metadata stream (hierarchy / chain_params for ANY component —
    // the Sound view's generated editors). cb gets the raw message
    // ({type, slot, component, data}).
    var componentListeners = [];
    var pendingComponentRequests = [];   // requestComponent calls made before the socket opened
    function emitComponent(msg) {
        for (var i = 0; i < componentListeners.length; i++) {
            try { componentListeners[i](msg); } catch (e) { /* keep alive */ }
        }
    }

    function resolveWaiters(arr, val) {
        while (arr.length) arr.shift()(val);
    }

    function handleMessage(msg) {
        switch (msg.type) {
            case "param_update":
                if (msg.params) {
                    for (var k in msg.params) {
                        if (Object.prototype.hasOwnProperty.call(msg.params, k)) {
                            cache[k] = msg.params[k];
                        }
                    }
                    emit(msg.params, msg.slot);
                }
                break;
            case "hierarchy":
                // Only the page's own component drives the custom UI.
                if (msg.component === component) {
                    hierarchyData = msg.data;
                    resolveWaiters(hierarchyWaiters, hierarchyData);
                }
                emitComponent(msg);
                break;
            case "chain_params":
                if (msg.component === component) {
                    chainParamsData = msg.data;
                    resolveWaiters(chainParamsWaiters, chainParamsData);
                }
                emitComponent(msg);
                break;
            case "tool_info":
                status.toolId = (typeof msg.id === "string") ? msg.id : "";
                emitStatus();
                break;
            // slot_info / custom_ui / error are not needed by the module UI.
        }
    }

    function connect() {
        ws = new WebSocket(wsUrl);

        ws.onopen = function () {
            reconnectDelay = 1000;
            status.state = "open";
            emitStatus();
            if (isTool) {
                ws.send(JSON.stringify({ type: "subscribe_tool" }));
            } else {
                ws.send(JSON.stringify(subscribeMsg));
            }
            if (wantMixer) {
                ws.send(JSON.stringify({ type: "subscribe_mixer" }));
            }
            if (listenedSlot !== null) {
                ws.send(JSON.stringify({ type: "listen_slot", slot: listenedSlot }));
            }
            while (pendingComponentRequests.length) ws.send(pendingComponentRequests.shift());
        };

        ws.onmessage = function (e) {
            var msg;
            try { msg = JSON.parse(e.data); } catch (err) { return; }
            if (msg && msg.type) handleMessage(msg);
        };

        ws.onclose = function () {
            ws = null;
            status.state = "closed";
            emitStatus();
            setTimeout(connect, reconnectDelay);
            reconnectDelay = Math.min(reconnectDelay * 2, RECONNECT_MAX);
        };

        ws.onerror = function () {
            try { if (ws) ws.close(); } catch (e) { /* ignore */ }
        };
    }

    connect();

    window.schwungRemote = {
        // the component this page edits (its key prefix: component + ":")
        component: component,

        getParam: function (key) {
            // Resolve from the local cache. Values stream in via param_update
            // shortly after subscribe, so early reads may be undefined — the
            // same best-effort contract as the iframe path's seed/onParamChange.
            return Promise.resolve(cache[key]);
        },

        setParam: function (key, value) {
            if (ws && ws.readyState === WebSocket.OPEN) {
                if (isMasterFx) {
                    ws.send(JSON.stringify({
                        type: "set_master_fx_param",
                        key: key,
                        value: String(value)
                    }));
                    return;
                }
                ws.send(JSON.stringify({
                    type: "set_param",
                    slot: isTool ? 0 : slot,
                    key: key,
                    value: String(value)
                }));
            }
        },

        onParamChange: function (callback) {
            listeners.push(callback);
            // Replay whatever we already have so a late subscriber is seeded.
            if (Object.keys(cache).length) {
                try { callback(copyCache()); } catch (e) { /* ignore */ }
            }
        },

        getHierarchy: function () {
            if (hierarchyData !== null) return Promise.resolve(hierarchyData);
            return new Promise(function (resolve) { hierarchyWaiters.push(resolve); });
        },

        getChainParams: function () {
            if (chainParamsData !== null) return Promise.resolve(chainParamsData);
            return new Promise(function (resolve) { chainParamsWaiters.push(resolve); });
        },

        resubscribe: function () {
            // Re-request a fresh push over our own socket. Tool pop-out uses the
            // params-only refetch (a full subscribe would re-send custom_ui).
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify(isTool ? { type: "refetch_tool" }
                                              : subscribeMsg));
            }
        },

        // onStatus(cb): connection/tool state for the app's pill. cb gets
        // {state:"open"|"closed", toolId:string|null} now and on every change.
        onStatus: function (cb) {
            statusListeners.push(cb);
            try { cb(status); } catch (e) { /* ignore */ }
        },

        // subscribeMixer(): opt in to the mixer surface (chain:<n>:/move_fx:<n>:
        // wire keys, seeded then pushed live). Sticky across reconnects. Values
        // arrive via onParamChange like everything else.
        subscribeMixer: function () {
            wantMixer = true;
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ type: "subscribe_mixer" }));
            }
        },

        // requestComponent(slot, component): ask for one component's
        // hierarchy + chain_params + current values (the Sound view's
        // generated editors). Metadata arrives via onComponentData; values
        // via onParamChange (second arg = the message's slot).
        requestComponent: function (compSlot, component) {
            var m = JSON.stringify({ type: "get_hierarchy", slot: compSlot, component: component });
            if (ws && ws.readyState === WebSocket.OPEN) ws.send(m);
            /* not open yet (first load, or a reconnect): send it on open —
             * dropping it left a card on "loading…" until its timeout */
            else pendingComponentRequests.push(m);
        },
        onComponentData: function (cb) { componentListeners.push(cb); },

        // listenSlot(slot)/unlistenSlot(slot): stream device-side edits for a
        // position's components (notify-ring fan-out only, no seed). Sticky
        // across reconnects for the one position last listened to.
        listenSlot: function (compSlot) {
            listenedSlot = compSlot;
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ type: "listen_slot", slot: compSlot }));
            }
        },
        unlistenSlot: function (compSlot) {
            if (listenedSlot === compSlot) listenedSlot = null;
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ type: "unlisten_slot", slot: compSlot }));
            }
        },

        // setParamAt(slot, key, value): a write addressed to a specific chain
        // position — the tool page is pinned to slot 0, but the Sound view
        // edits the SELECTED track's components.
        // surface(pkts): the Screen view's gestures, as the Move's own
        // controls send them — [[status, d1, d2], ...] in order. The manager
        // puts them on the remote-surface ring; the shim replays them on the
        // route a hardware press takes (src/host/remote_surface.h).
        surface: function (pkts) {
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ type: "surface", pkts: pkts }));
            }
        },

        setParamAt: function (compSlot, key, value) {
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ type: "set_param", slot: compSlot, key: key, value: String(value) }));
            }
        }
    };
})();
