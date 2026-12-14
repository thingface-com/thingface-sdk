/* SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 START BIT SISTEMAS LTDA
 *
 * ThingFace adapter for ESPUI (F2 T16.2, scope §6.15): the WebSocket of the ESPUI front, through the device's channel
 * of the ThingFace lib (`send`/`on` of /_devui/v1.js), with no HTTP proxy and no socket of its own.
 *
 * The front of ESPUI 2.2.4 is ESPUI's: controls.js opens a WebSocket in its start() and talks ESPUI's own protocol
 * over it (text frames: JSON from the device, "cmd:value:id" from the page). On the device that socket is
 * ws://<host>:<port> and a path; in the bundle, tools/pack_espui.py names it "devui-ws" in place of the path, so
 * controls.js asks for "ws://" + host + ":" + port + "devui-ws": no path (the cloud refuses a quoted absolute one) and
 * no URL a browser could open. The page of a device runs behind the cloud's CSP and in an opaque origin, where a socket
 * of the page's own would never open anyway. So this file, loaded before controls.js, puts in its place an object with
 * the same face (readyState, onopen, onmessage, onclose, onerror, send, close) for that name only: a URL that ends with
 * it never reaches the browser's WebSocket. Any other URL, the lib's own channel included, gets the browser's.
 *
 * The object opens when the device is online (the lib's state "online") and closes when it is not; ESPUI's own timer
 * then makes a new one every 5 s, as it does after a dropped socket. On open it says "bwopen:0" to the device, the
 * adapter's one addition to ESPUI's protocol: the device takes it as a new socket of this tab (WS_EVT_CONNECT on the
 * ESPUI server) and sends the whole UI again. Only one object is live: a new one detaches the one before, silently.
 *
 * Also here, for the cloud's CSP: the inline handlers of the controls ESPUI draws (onchange='numberchange(16)'...),
 * which the CSP refuses, are taken by a listener of the document, for ESPUI's functions with literal arguments only
 * (below).
 *
 * Also here, for the opaque origin (decision of 16/10, "UIs de placa sem cookies"): controls.js keeps the graphs'
 * points in localStorage ("espuigraphs"), which throws there; an in-memory store takes its place, so a graph keeps its
 * points while the tab lives (not across visits, as it did on the device's own origin). */
(function () {
  "use strict";
  var Native = window.WebSocket;
  var CONNECTING = 0, OPEN = 1, CLOSING = 2, CLOSED = 3;
  var SOCKET_NAME = "devui-ws"; // tools/pack_espui.py, SOCKET_NAME: the name of ESPUI's socket in the bundle
  var devicePromise = null;
  var live = null;

  function device() {
    if (!devicePromise) {
      // an absolute URL: a classic script of an opaque origin is "CORS-cross-origin", and import() resolves a bare
      // path of it against about:blank (seen in Chromium on 16/10)
      devicePromise = import(new URL("/_devui/v1.js", window.location.href).href).then(function (m) {
        return m.connect();
      });
      // a lib that did not load is asked again by the next socket (ESPUI makes one every 5 s while closed)
      devicePromise.catch(function () { devicePromise = null; });
    }
    return devicePromise;
  }

  // ESPUI's socket: what controls.js asks for ends with the name (never parsed as a URL: "ws://host:devui-ws" is not
  // one, and whatever it is, it never goes to the browser)
  function isEspuiSocket(url) {
    var u = String(url);
    return u.length >= SOCKET_NAME.length && u.slice(-SOCKET_NAME.length) === SOCKET_NAME;
  }

  function DevuiSocket(url) {
    var self = this;
    this.url = String(url);
    this.readyState = CONNECTING;
    this.protocol = "";
    this.extensions = "";
    this.bufferedAmount = 0;
    this.binaryType = "blob";
    this.onopen = null;
    this.onmessage = null;
    this.onclose = null;
    this.onerror = null;
    this._dev = null;
    this._off = [];
    if (live) live._detach();
    live = this;
    device().then(function (dev) {
      if (self.readyState === CLOSED) return;
      self._dev = dev;
      self._off.push(dev.on("message", function (data) {
        if (self.readyState !== OPEN) return;
        // the lib gives a TEXT message that is JSON as the parsed value; ESPUI parses the text itself
        self._fire("message", { data: typeof data === "string" ? data : JSON.stringify(data) });
      }));
      self._off.push(dev.on("state", function (s) { self._state(s); }));
      self._state(dev.state);
    }, function (err) {
      console.warn("ESPUI: o canal da placa não abriu", err);
      self._close(1006);
    });
  }

  DevuiSocket.CONNECTING = DevuiSocket.prototype.CONNECTING = CONNECTING;
  DevuiSocket.OPEN = DevuiSocket.prototype.OPEN = OPEN;
  DevuiSocket.CLOSING = DevuiSocket.prototype.CLOSING = CLOSING;
  DevuiSocket.CLOSED = DevuiSocket.prototype.CLOSED = CLOSED;

  DevuiSocket.prototype._fire = function (type, ev) {
    var fn = this["on" + type];
    if (typeof fn === "function") {
      try {
        fn.call(this, ev);
      } catch (e) {
        console.error(e);
      }
    }
  };

  DevuiSocket.prototype._state = function (s) {
    if (s === "online") {
      if (this.readyState !== CONNECTING) return;
      this.readyState = OPEN;
      this._fire("open", {});
      // bwopen lost, the device would never send the UI: the socket closes, and ESPUI's timer makes a new one
      if (this.readyState === OPEN) this._send("bwopen:0", true);
    } else if (s === "closed" || (this.readyState === OPEN && s !== "connecting")) {
      // the device went offline, the cloud's channel dropped, or the lib stopped for good
      this._close(s === "closed" ? 1000 : 1006);
    }
  };

  DevuiSocket.prototype._send = function (text, closeOnFail) {
    var self = this;
    var dev = this._dev;
    if (!dev) return;
    dev.send(text).catch(function (err) {
      // OFFLINE while the state turns, RATE_LIMITED, FORBIDDEN (a reader with no READER_DATA): ESPUI resends nothing
      console.warn("ESPUI: envio à placa recusado", err && err.code);
      // FORBIDDEN stays as it is: a new socket would be refused the same
      if (closeOnFail && live === self && !(err && err.code === "FORBIDDEN")) self._close(1006);
    });
  };

  DevuiSocket.prototype.send = function (data) {
    if (this.readyState === CONNECTING) {
      throw new DOMException("Still in CONNECTING state.", "InvalidStateError");
    }
    if (this.readyState !== OPEN) return;
    this._send(String(data));
  };

  DevuiSocket.prototype._detach = function () {
    this._off.forEach(function (off) { off(); });
    this._off = [];
    this.readyState = CLOSED;
  };

  DevuiSocket.prototype._close = function (code) {
    if (this.readyState === CLOSED) return;
    this._detach();
    if (live === this) live = null;
    this._fire("close", { code: code, reason: "", wasClean: code === 1000 });
  };

  DevuiSocket.prototype.close = function () {
    this._close(1000);
  };

  function WebSocketOrDevui(url, protocols) {
    if (isEspuiSocket(url)) return new DevuiSocket(url);
    return protocols === undefined ? new Native(url) : new Native(url, protocols);
  }
  WebSocketOrDevui.prototype = Native.prototype;
  WebSocketOrDevui.CONNECTING = CONNECTING;
  WebSocketOrDevui.OPEN = OPEN;
  WebSocketOrDevui.CLOSING = CLOSING;
  WebSocketOrDevui.CLOSED = CLOSED;
  window.WebSocket = WebSocketOrDevui;

  // The controls ESPUI draws carry inline handlers (onmousedown='buttonclick(3, true)', onchange='numberchange(16)',
  // onClick='switcher(7,null)'...), which the cloud's CSP refuses (script-src has no 'unsafe-inline'; no eval either).
  // Each one is a call of one of ESPUI's functions with literal arguments: as soon as a control is drawn, its handler
  // attribute is read here with that grammar only, moved to a data- attribute (so the browser never refuses it), and
  // a listener on the document makes the same call when the event comes. Anything else in an on... attribute is left
  // as it was, and the CSP refuses it as before.
  var ESPUI_CALLS = ["buttonclick", "padclick", "numberchange", "textchange", "selectchange", "switcher", "tabclick"];
  var ESPUI_CONSTS = { UP: 0, DOWN: 1, LEFT: 2, RIGHT: 3, CENTER: 4 }; // controls.js's const of the pads
  var EVENTS = ["click", "change", "mousedown", "mouseup"];
  var CALL = /^\s*([A-Za-z_$][\w$]*)\s*\(([^()]*)\)\s*;?\s*$/;

  function parseCall(text) {
    var m = CALL.exec(text || "");
    if (!m || ESPUI_CALLS.indexOf(m[1]) < 0) return null;
    var args = [];
    var parts = m[2].trim() === "" ? [] : m[2].split(",");
    for (var i = 0; i < parts.length; i++) {
      var a = parts[i].trim();
      if (/^-?\d+$/.test(a)) args.push(Number(a));
      else if (a === "true") args.push(true);
      else if (a === "false") args.push(false);
      else if (a === "null") args.push(null);
      else if (Object.prototype.hasOwnProperty.call(ESPUI_CONSTS, a)) args.push(ESPUI_CONSTS[a]);
      else return null;
    }
    return { fn: m[1], args: args };
  }

  function takeHandlers(el) {
    if (!el || el.nodeType !== 1) return;
    var all = [el].concat(Array.prototype.slice.call(el.querySelectorAll("*")));
    all.forEach(function (node) {
      EVENTS.forEach(function (type) {
        var attr = "on" + type;
        if (!node.hasAttribute(attr)) return;
        var text = node.getAttribute(attr);
        if (!parseCall(text)) return;
        node.setAttribute("data-bw-" + attr, text);
        node.removeAttribute(attr);
      });
    });
  }

  new MutationObserver(function (records) {
    records.forEach(function (r) {
      Array.prototype.forEach.call(r.addedNodes, takeHandlers);
    });
  }).observe(document.documentElement, { childList: true, subtree: true });

  EVENTS.forEach(function (type) {
    document.addEventListener(type, function (ev) {
      for (var node = ev.target; node && node.nodeType === 1; node = node.parentElement) {
        var text = node.getAttribute("data-bw-on" + type);
        if (text === null) continue;
        var call = parseCall(text);
        if (call && typeof window[call.fn] === "function") window[call.fn].apply(node, call.args);
        return;
      }
    }, false);
  });

  // localStorage throws in the opaque origin: an in-memory Storage for controls.js's graphs
  var storageWorks = false;
  try {
    storageWorks = !!window.localStorage;
  } catch (e) {
    storageWorks = false;
  }
  if (!storageWorks) {
    var mem = new Map();
    var memory = {
      getItem: function (k) { return mem.has(String(k)) ? mem.get(String(k)) : null; },
      setItem: function (k, v) { mem.set(String(k), String(v)); },
      removeItem: function (k) { mem.delete(String(k)); },
      clear: function () { mem.clear(); },
      key: function (i) { return Array.from(mem.keys())[i] || null; },
      get length() { return mem.size; }
    };
    try {
      Object.defineProperty(window, "localStorage", { value: memory, configurable: true });
    } catch (e) {
      console.warn("ESPUI: sem localStorage; os gráficos não guardam os pontos", e);
    }
  }
})();
