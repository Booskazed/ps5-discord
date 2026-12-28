// SPDX-License-Identifier: GPL-3.0-or-later
// Dcord PS5 Control Center (NPXS40003) menu.
// Renders the Dcord menu inside the dock button's own popup, using the
// react-native build that Control Center already ships. Falls back to Sony's
// FunctionControl list if the custom view cannot render.
// Pure ASCII so RNPS EvalScript (UTF-16 length) never truncates bytes.
(function (g) {
  if (g.__dcordPanelInstalled) return;

  var ASSETS = "/user/data/dcord/menu/";
  var CONTROL_ID = "dcord";
  var hasOwn = Object.prototype.hasOwnProperty;

  function log(msg) {
    try {
      if (g.console && g.console.log) g.console.log("[dcord] " + msg);
      else if (typeof g.nativeLoggingHook === "function")
        g.nativeLoggingHook("[dcord] " + msg, 1);
    } catch (e) {}
  }

  function ownKeys(obj) {
    try { return Object.getOwnPropertyNames(obj); }
    catch (e) { return []; }
  }

  function has(obj, k) {
    try { return obj != null && hasOwn.call(obj, k); }
    catch (e) { return false; }
  }

  function shallowCopy(obj) {
    var out = {};
    for (var k in obj) {
      if (has(obj, k)) out[k] = obj[k];
    }
    return out;
  }

  function findExports(predicate) {
    var sources = [];
    if (g.base_dll && g.base_dll.c) sources.push(g.base_dll.c);
    if (g.__dcordRequire && g.__dcordRequire.c) sources.push(g.__dcordRequire.c);
    for (var s = 0; s < sources.length; s++) {
      var cache = sources[s];
      var ids = ownKeys(cache);
      for (var i = 0; i < ids.length; i++) {
        var entry = cache[ids[i]];
        var ex = entry && entry.exports;
        if (!ex || (typeof ex !== "object" && typeof ex !== "function")) continue;
        try {
          if (predicate(ex, ids[i])) return ex;
        } catch (e) {}
      }
    }
    return null;
  }

  var React = findExports(function (ex) {
    return typeof ex.createElement === "function" &&
           typeof ex.useState === "function" &&
           typeof ex.useEffect === "function";
  });

  if (!React) {
    log("ERROR: React not found in base_dll or require cache");
    return;
  }
  g.__dcordPanelInstalled = true;

  var h = React.createElement;
  var ControlButton = null;
  var FunctionControlComp = null;
  var waitingButtons = [];

  function findFunctionControl() {
    if (FunctionControlComp) return FunctionControlComp;
    var mod = findExports(function (ex) {
      return has(ex, "FunctionControl") &&
             (typeof ex.FunctionControl === "function" ||
              (ex.FunctionControl && typeof ex.FunctionControl === "object"));
    });
    if (mod && mod.FunctionControl) {
      FunctionControlComp = mod.FunctionControl;
      log("found FunctionControl in module cache");
    }
    return FunctionControlComp;
  }

  function notifyButtonReady() {
    var list = waitingButtons.slice();
    waitingButtons.length = 0;
    for (var i = 0; i < list.length; i++) {
      try { list[i](); } catch (e) {}
    }
  }

  // ---- Words: written here in English; the core sends them in the language it shows ----
  // app/tools/i18n/gen.py collects every tr, Tn and Tf below. Texts are only translated where they
  // are drawn: ids, sections and comparisons stay English.
  var theme; // src/themes.h; an older core sends none
  var language = 0, words = {}; // languages.h; { English: text, or its plural forms }
  function tr(text) { var t = words[text]; return typeof t === "string" ? t : text; }
  function TN(text) { return text; } // marks a text that is translated later
  function fill(text, values) { return text.replace(/\{(\d)\}/g, function (all, i) { return values[i]; }); }
  function Tf(text) { return fill(tr(text), Array.prototype.slice.call(arguments, 1)); }
  // one or many: with {0} for the number.
  function Tn(one, many, n) {
    var t = words[one], slavic = n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? 1 : 2, form = n === 1 ? 0 : 1;
    if (language === 3 || language === 6 || language === 9) form = n > 1 ? 1 : 0;
    else if (language === 7) form = n === 1 ? 0 : slavic;
    else if (language === 8) form = n % 10 === 1 && n % 100 !== 11 ? 0 : slavic;
    return fill(t && typeof t === "object" && t[form] || (n === 1 ? one : many), [n]);
  }

  // The core's own words when a picked status was not saved for the account (src/web.c).
  TN("Couldn't save your status. Your previous status is still active."); TN("Couldn't confirm your status. Check it in Discord on another device.");
  // Words of the core that no other list here has. Without a server, the server's name is one of them.
  TN("You"); TN("Group"); TN("Group call"); TN("Voice room"); TN("Direct message"); TN("Room ended");
  function serverOf(q) { return q.guild ? q.server : tr(q.server || ""); }

  // ---- Model: the call, its people, the rooms and the chats come from the core ----
  var W = 682, W_VOICE = 701, W_CHAT = 1177;

  function roomById(id) {
    for (var i = 0; i < state.rooms.length; i++) if (state.rooms[i].id === id) return state.rooms[i];
    return null;
  }
  function here() { return { id: state.room, name: state.name || tr("Voice call"), server: state.server_name, guild: state.guild, icon: state.icon }; }
  function inRoom(r) { return state.connected && state.room === r.id; }
  function isLive(r) { return r.count > 0 || inRoom(r); }

  // The settings: the same list as the in-game overlay's (src/settings_model.h), sent by the
  // core. A setting added there gets its row here by its type, with no code of its own.
  // "pref-" + key -> { title, help, type: toggle, choice, slider or device, min, labels }; labels: each value's text.
  var SETTINGS = {
    status: { title: "Status", type: "choice", min: 0, labels: ["Online", "Idle", "Do Not Disturb", "Invisible"], help: "How other people see you on Discord." } // gen.py: menu
  };
  // A group is a page, or for a single setting a row on the Settings page.
  var PAGES = {}, SINGLES = [], learned = false;
  var GLYPHS = { Voice: "speaker", "Go Live": "live", Overlay: "chat", Alerts: "bell" }, JOINS = { Headset: "Voice" };
  function learn(groups) {
    SETTINGS = { status: SETTINGS.status };
    PAGES = {};
    SINGLES = [];
    groups.forEach(function (group) {
      var title = JOINS[group.title] || group.title, id = "set-" + title;
      if (!PAGES[id]) PAGES[id] = { title: title, glyph: GLYPHS[title] || "settings", rows: [] };
      group.rows.forEach(function (q) {
        if (!/^(toggle|choice|slider)$/.test(q.type) && !(q.type === "device" && /^(in|out)put$/.test(q.key))) return; // from a newer core
        SETTINGS["pref-" + q.key] = q; // the prefix: a key may be the name of a button here
        PAGES[id].rows.push("pref-" + q.key);
      });
    });
    for (var id in PAGES) {
      if (PAGES[id].rows.length > 1) continue;
      SINGLES = SINGLES.concat(PAGES[id].rows);
      delete PAGES[id];
    }
    // A new core without the page or setting that is open.
    function there(view) { return view.indexOf("set-") !== 0 || !!PAGES[view]; }
    nav.stack = nav.stack.filter(function (at) { return there(at[0]); });
    if (!there(nav.view) || nav.picker && !SETTINGS[nav.picker]) goHome();
  }
  // A page's rows: without the overlay menu there is no button to choose.
  function rowsOf(view) {
    return PAGES[view].rows.filter(function (id) { return !/^pref-overlay_(open|hold)$/.test(id) || !SETTINGS["pref-overlay_menu"] || valueOf("pref-overlay_menu"); });
  }
  // The microphones or outputs to choose from. An open list stays as it was opened, whatever is
  // plugged in or out meanwhile.
  function devices(id) { return nav.picker === id && nav.devices || state.audio[id.slice(5)] || { at: 0, all: [] }; }
  // Bluetooth has no numbers here: another headset shows by its name.
  function sameDevice(a, b) { return a.choice === b.choice && a.vid === b.vid && a.pid === b.pid && (a.choice !== 3 || a.name === b.name); }
  // src/overlay.c overlay_audio_field_policy: "o.o.i.i;in:selected:choice.vid.pid~name,...;out:..."
  function readDevices(text) {
    var out = {};
    text.split(";").slice(1).forEach(function (part) {
      var f = part.split(":");
      out[f[0] + "put"] = { at: +f[1], all: f[2].split(",").map(function (one) {
        var n = /^(\d+)\.(\d+)\.(\d+)~(.*)$/.exec(one), name = n[4]; // anything else: no list (apply)
        try { name = decodeURIComponent(name); } catch (e) { name = unescape(name); } // not UTF-8
        return { choice: +n[1], vid: +n[2], pid: +n[3], name: name };
      }) };
    });
    return out;
  }
  function deviceText(d) {
    var inside = d.choice ? null : /^Automatic \((.*)\)$/.exec(d.name); // the device in use now
    if (inside) return tr("Automatic") + " (" + (inside[1] === "TV / Controller" ? tr("TV / Controller") : inside[1]) + ")";
    return d.choice < 2 ? tr(d.name) : d.name;
  }
  function valueOf(id) {
    if (SETTINGS[id].type === "device") return devices(id).at;
    var v = id === "status" ? state.status : state.prefs[id];
    return typeof v === "number" ? v : SETTINGS[id].min;
  }
  // The value texts to choose from. A 720p stream sends at most 10 Mbit/s: broadcast.c bitrate_for.
  function labelsOf(id) {
    if (SETTINGS[id].type === "device") return devices(id).all.map(deviceText);
    var all = SETTINGS[id].labels;
    return (id === "pref-golive_bitrate" && valueOf("pref-golive_quality") < 2 ? all.slice(0, 10) : all).map(tr);
  }
  function valueText(id) { var all = labelsOf(id); return all[Math.min(valueOf(id) - SETTINGS[id].min, all.length - 1)] || ""; }

  var state = {
    connected: false, joining: false, muted: false, deaf: false, live: false,
    loaded: false, ready: false, rooms: [], roomsTotal: 0, roomsLive: 0, error: "",
    prefs: {}, status: 0, audio: {},
    room: "", guild: "", icon: "", name: "", server_name: "", target: null,
    waiting: 0, chats: null, chatsAt: 0, channels: [], channelsOf: "", // chats: { recent, friends, servers }
    joinedAt: 0,
    people: [],
    messages: {
      general: [["Nova", "2:36 PM", "One more round?"], ["Rin", "2:37 PM", "I\u2019m in"], ["Nova", "2:38 PM", "Kai, you ready?"]],
      clips: [["Rin", "2:33 PM", "Did you save that last play?"], ["Kai", "2:35 PM", "Uploading it now."], ["Rin", "2:38 PM", "Send it here!"]]
    }
  };
  var nav = { view: "home", cursor: "rooms", top: 0, ids: [], order: "", refocus: false, stack: [], picker: null, devices: null, pickerOpen: false, pickerRun: 0, visit: 0, server: "", guild: "", message: "", empty: -1, opening: -1 };
  var ui = { broken: false, listeners: [] };

  function emit() {
    var list = ui.listeners.slice();
    for (var i = 0; i < list.length; i++) {
      try { list[i](); } catch (e) { log("listener: " + e); }
    }
  }

  function useModel() {
    var rev = React.useState(0);
    React.useEffect(function () {
      var cb = function () { rev[1](function (n) { return n + 1; }); };
      ui.listeners.push(cb);
      return function () {
        var at = ui.listeners.indexOf(cb);
        if (at >= 0) ui.listeners.splice(at, 1);
      };
    }, []);
  }

  function person(id) {
    for (var i = 0; i < state.people.length; i++) {
      if (state.people[i].id === id) return state.people[i];
    }
    return null;
  }

  function talking() {
    if (!state.connected || state.deaf) return false;
    for (var i = 0; i < state.people.length; i++) if (state.people[i].talking) return true;
    return false;
  }

  // ---- Core API: the app's own local HTTP interface ----
  var CORE = "http://127.0.0.1:9041", key = "";
  g.__dcordKey = function (text) { key = /^[0-9a-f]{64}$/.test(text) ? text : ""; };
  // done(status, data, text); status 0: no answer.
  var said = {}; // the last answer of each path, so a failure that repeats is logged once
  function api(method, path, body, done, again, wait) {
    if (!key) try { console.log("[dcord] key"); } catch (e) {} // answered before this returns
    var over = false, x = null, timer = 0;
    function end(status) {
      if (over) return;
      over = true;
      clearTimeout(timer);
      if (status === 403) { // refused before doing anything: the core restarted and has a new key
        key = "";
        learned = false;
        if (!again) return api(method, path.replace("settings=0", "settings=1"), body, done, true, wait);
      }
      var text = "", data = null;
      try { text = status ? String(x.responseText) : ""; data = JSON.parse(text); } catch (e) {}
      var what = method + " " + path.split("?")[0];
      if ((status < 200 || status > 299) && status !== said[what]) log("api " + what + ": " + status + (status === 403 ? " " + text.slice(0, 40) : ""));
      said[what] = status;
      try { if (done) done(status, data, text); } catch (e) { log("api " + path + ": " + e); }
    }
    if (!key || !g.XMLHttpRequest) return end(0);
    try {
      x = new g.XMLHttpRequest();
      x.onreadystatechange = function () { if (x.readyState === 4) end(x.status); };
      x.onerror = function () { end(0); };
      x.open(method, CORE + path);
      x.setRequestHeader("X-Discord-Native", "1");
      x.setRequestHeader("X-Dcord-Menu", "1");
      x.setRequestHeader("X-Core-Key", key);
      if (body) x.setRequestHeader("Content-Type", "application/json");
      timer = setTimeout(function () { end(0); try { x.abort(); } catch (e) {} }, wait || 10000);
      x.send(body ? JSON.stringify(body) : null);
    } catch (e) { log("api " + path + ": " + e); end(0); }
  }

  // Values the core does not know yet: a slider that is still moving, and a status that
  // Discord has not confirmed.
  var later = {}, statusAt = 0, account = "", meNow = "";
  function fresh(id) { return !!later[id] || (id === "status" && Date.now() - statusAt < 8000); }

  function apply(d) {
    var c = d.call, p = d.prefs || {};
    var me = d.me || "";
    if (me !== meNow) { // signed out, or another account: nothing of the one before stays on screen
      if (meNow) {
        chat = join.room = state.chats = null;
        state.rooms = [];
        state.channels = [];
        state.channelsOf = "";
        drawings = {}; // the core deleted them, and draws nothing more of theirs
        asks = [];
        goHome();
      }
      if (me && account && me !== account) boxes = {}; // drafts come back only to who wrote them
      account = me || account;
      meNow = me;
    }
    var had = state.connected;
    state.loaded = true;
    state.ready = d.ready === true;
    state.connected = !!c.channel && c.state !== "idle" && c.state !== "error";
    state.joining = state.connected && c.state !== "connected";
    state.muted = c.mute === true || c.system_mute === true;
    state.deaf = c.deaf === true;
    state.live = state.connected && (c.live === "live" || c.live === "starting");
    state.room = state.connected ? c.channel : "";
    state.guild = state.connected ? c.guild || "" : "";
    state.icon = state.connected ? c.icon || "" : "";
    state.name = c.name;
    state.server_name = c.server ? state.guild ? c.server : tr(c.server) : state.connected ? tr("Direct call") : "";
    state.joinedAt = c.since_ms || 0;
    var old = {};
    state.people.forEach(function (q) { old[q.id] = q; });
    state.people = c.people.filter(function (q) { return !q.self; }).map(function (q) {
      var keep = fresh(q.id) && old[q.id];
      return { id: q.id, name: q.name, avatar: q.avatar, talking: c.speaking.indexOf(q.id) >= 0, micOff: q.mute || q.deaf,
        volume: keep ? keep.volume : q.volume, muted: q.silenced };
    });
    state.roomsTotal = d.rooms_total;
    state.roomsLive = d.rooms_live;
    if (d.rooms) state.rooms = d.rooms.map(function (q) {
      return { id: q.channel, guild: q.guild, name: q.unnamed ? tr(q.name) : q.name, server: serverOf(q), names: q.you ? tr("You") + q.names.slice(3) : q.names, count: q.count, owned: q.owned, icon: (d.icons || {})[q.guild || q.channel] || "", faces: q.faces || [] };
    });
    state.waiting = d.waiting || 0;
    if (d.chats) { state.chats = d.chats; state.chatsAt = Date.now(); }
    if (d.channels) { state.channels = d.channels; state.channelsOf = d.guild; }
    if (d.audio) { try { state.audio = readDevices(d.audio.list); } catch (e) { state.audio = {}; log("devices: " + e); } state.audio.overlay = d.audio.overlay; }
    if (nav.empty === nav.visit && nav.cursor === "back") { // the list arrived
      if (nav.view === "rooms") nav.cursor = startRoom();
      else if (LISTS[nav.view]) nav.cursor = firstItem();
    }
    if (chat && d.chat === chat.id && inChat()) {
      if (d.faces) chat.list.forEach(function (m) { m.icon = m.icon || d.faces[m.who] || ""; });
      if (chat.newest !== null && version(d) !== chat.newest) chat.stale = true;
      if (chat.stale && Date.now() >= chat.next) loadChat();
    }
    var whose = p.user === undefined ? null : p.user; // null: a core that does not say
    if (whose !== prefsOf) { // the PS5 changed users: nothing half done goes to the next one
      for (var wait in later) { clearTimeout(later[wait]); later[wait] = 0; }
      state.prefs = {};
      nav.pickerRun++; // an open list was theirs
      closePicker();
      prefsOf = whose;
    }
    for (var id in p) if (!fresh("pref-" + id)) state.prefs["pref-" + id] = p[id];
    if (Array.isArray(d.settings)) {
      learned = true;
      language = d.language;
      words = d.words || {};
      theme = d.theme;
      wear(d.colors);
      learn(d.settings);
    } else if (d.language !== language || d.theme !== theme) { more = more || learned; learned = false; } // the words and colours come with the settings; none came: at the next answer
    if (join.room && c.state === "error") joinFailed(c.error);
    else if (had && c.state === "error") state.error = tr(c.error || "The call ended."); // also a join that failed while connecting
    else if (join.room && state.room === join.room.id) joined();
    if (!state.connected && !(join.room && nav.view === "switch")) leaveCallPages(); // between two calls there may be none
  }
  // A call that ended has no pages left, not even behind Circle.
  var CALL_PAGES = { voice: 1, leave: 1, live: 1, "switch": 1 };
  function leaveCallPages() {
    nav.stack = nav.stack.filter(function (at) { return !CALL_PAGES[at[0]]; });
    if (nav.view === "switch") goBack(true);
    else if (CALL_PAGES[nav.view]) goHome(true);
  }
  var LISTS = { rooms: 1, server: 1, chats: 1, friends: 1, guilds: 1, channels: 1 };
  // What the open page needs besides the call.
  // Eight people of the open chat without a picture, the newest first, other ones each time.
  function missingFaces() {
    var seen = {}, out = chat.list.slice().reverse().filter(function (m) { return !m.icon && m.who && !seen[m.who] && (seen[m.who] = 1); });
    if (!out.length) return "";
    var from = chat.turn++ * 8 % out.length;
    return "&faces=" + out.slice(from, from + 8).map(function (m) { return m.who + "_" + (m.hash || ""); }).join();
  }
  function pageQuery() {
    switch (nav.view) {
      case "rooms": case "server": case "switch": return "&rooms=1";
      case "chats": case "friends": case "guilds": return state.chats && Date.now() - state.chatsAt < 3000 ? "" : "&chats=1";
      case "channels": return "&guild=" + nav.guild;
      case "set-Voice": return "&audio=1";
      case "chat": case "message": return chat ? "&chat=" + chat.id + missingFaces() : "";
    }
    return "";
  }
  // One GET at a time. An answer from before or during a change here is dropped, and asked again.
  var asking = false, more = false, posting = 0, era = 0, picks = 0, prefsOf = null;
  function sync() {
    if (!ui.open || core.up === false) return; // nobody is looking, or nobody answers
    markRead();
    more = true;
    if (asking || posting) return;
    asking = true;
    more = false;
    var now = era;
    // The list of settings comes once from each core, together with their values.
    api("GET", "/api/menu?settings=" + (learned ? 0 : 1) + pageQuery(), null, function (status, d) {
      asking = false;
      if (now !== era) return sync();
      if (join.room && Date.now() > join.until) joinFailed();
      if (status === 200 && d && d.call) apply(d);
      emit();
      if (more) sync();
    });
  }
  function act(path, body, done) {
    // A status is saved at Discord, which can take a while: the menu goes on meanwhile.
    var visit = nav.visit, pick = path === "/api/status" ? ++picks : 0;
    state.error = "";
    if (!pick) { posting++; era++; }
    api("POST", path, body, function (status, d, text) {
      var ok = status >= 200 && status < 300, replaced = pick && pick !== picks; // a newer pick speaks for itself
      if (!pick) posting--;
      if (!ok && pick && !replaced) statusAt = 0; // the menu may be closed: its icon shows it too
      if (!ok && !replaced && ui.open) {
        if (visit === nav.visit) state.error = status === 409 || status === 400 ? tr(text)
          : pick ? tr("Couldn't confirm your status. Check it in Discord on another device.") : tr("Dcord did not answer. Try again.");
        log("post " + path + " " + status);
      }
      if (done) done(ok);
      sync();
    }, false, pick ? 90000 : 0);
  }
  // Held Left or Right changes a level many times a second: send only where it stops.
  function save(id, path, body) {
    clearTimeout(later[id]);
    later[id] = setTimeout(function () { later[id] = 0; act(path, body); }, 250);
  }

  function micOff() { return state.muted || state.deaf; }

  function openView(view, focus) {
    nav.picker = null;
    if (view === "set-Voice") { state.audio = {}; era++; } // the last visit's devices may be gone: none to pick until a new answer
    var seen = -1;
    for (var i = 0; i < nav.stack.length; i++) {
      if (nav.stack[i][0] === view) { seen = i; break; }
    }
    if (seen >= 0) nav.stack.splice(seen);
    else if (nav.view !== view) nav.stack.push([nav.view, nav.cursor, nav.top]);
    nav.view = view;
    nav.cursor = focus;
    nav.top = 0;
    nav.visit++;
    nav.empty = focus === "back" ? nav.visit : -1; // nothing to stand on yet: the first row, once there is one
    state.error = "";
    emit();
    if (pageQuery()) sync();
  }

  function goHome(keepError) {
    clearTimeout(shutTimer);
    nav.picker = null;
    nav.pickerOpen = false;
    nav.pickerRun++; // late events of an open list are for nobody
    nav.visit++;
    if (!keepError) state.error = "";
    nav.stack = [];
    nav.view = "home";
    nav.cursor = state.connected ? "voice" : "rooms";
    emit();
  }

  // Joined only when the core names that room: during a switch it still names the old one.
  var join = { room: null, until: 0, visit: 0 };
  function enterRoom(r) {
    if (join.room || !r) return;
    var mine = join = { room: r, until: Date.now() + 20000, visit: nav.visit };
    act("/api/menu/join", { guild: r.guild, channel: r.id }, function (ok) {
      if (!ok && join === mine && mine.room) joinFailed(state.error);
    });
    emit();
  }
  function joinFailed(why) {
    var here = join.visit === nav.visit;
    join.room = null;
    if (here && nav.view === "switch") goBack();
    if (here) state.error = tr(why || "Could not join.");
    emit();
  }
  // Circle in a call you just joined leads home, never to a stale Join or Switch page.
  function joined() {
    var here = join.visit === nav.visit;
    join.room = null;
    if (!here) return; // they went elsewhere meanwhile
    nav.stack = [["home", "voice"]];
    nav.view = "voice";
    nav.cursor = "mic";
    nav.top = 0;
    nav.visit++;
  }

  // Rooms lists the live rooms, the group calls and the servers; a server's page lists its voice channels.
  function servers() {
    var list = [], byId = {};
    state.rooms.forEach(function (q) {
      if (!q.guild) return;
      var s = byId[q.guild];
      if (!s) list.push(s = byId[q.guild] = { id: q.guild, name: q.server, owned: q.owned, icon: q.icon, live: 0, rooms: [] });
      s.rooms.push(q);
      if (isLive(q)) s.live++;
    });
    // Your own first, then those with somebody in a call.
    return list.sort(function (a, b) {
      return (b.owned ? 1 : 0) - (a.owned ? 1 : 0) || (b.live ? 1 : 0) - (a.live ? 1 : 0) || a.name.toLowerCase().localeCompare(b.name.toLowerCase()) || (a.id < b.id ? -1 : 1);
    });
  }
  function serverById(id) { return servers().filter(function (s) { return s.id === id; })[0] || null; }
  // What the open page lists: { id, section, server or room }.
  function roomItems() {
    var items = [];
    if (nav.view !== "rooms" && nav.view !== "server") return chatItems();
    function add(section) { return function (q) { items.push({ id: "room-" + q.id, section: section, room: q }); }; }
    if (nav.view === "server") {
      var s = serverById(nav.server), all = s ? s.rooms : [];
      all.filter(isLive).forEach(add(TN("Live now")));
      all.filter(function (q) { return !isLive(q); }).forEach(add(TN("Voice channels")));
      return items;
    }
    state.rooms.filter(function (q) { return q.guild && isLive(q); }).forEach(add(TN("Live now")));
    state.rooms.filter(function (q) { return !q.guild; }).forEach(add(TN("Group calls")));
    servers().forEach(function (q) { items.push({ id: "server-" + q.id, section: TN("Servers"), server: q }); });
    return items;
  }
  function firstRoom() {
    var view = nav.view;
    if (view !== "server") nav.view = "rooms";
    var items = roomItems();
    nav.view = view;
    return items.length ? items[0].id : "back";
  }
  // Your call, when it is listed (one with a single friend is not).
  function startRoom() { return state.connected && roomById(state.room) ? "room-" + state.room : firstRoom(); }
  function openServer(id) {
    var s = serverById(id);
    if (!s) return;
    nav.server = id;
    var live = s.rooms.filter(isLive);
    openView("server", "room-" + (state.connected && state.guild === id && roomById(state.room) ? state.room : (live[0] || s.rooms[0]).id));
  }

  function pickRoom(id) {
    var r = roomById(id);
    if (!r) return;
    if (!state.connected) return enterRoom(r);
    if (state.room === id) return openView("voice", "mic");
    state.target = r;
    openView("switch", "cancel");
  }

  // Returns false on the home view, where Circle should close the menu.
  function goBack(keepError) {
    if (nav.picker) {
      if (nav.pickerOpen) shutPicker(); else closePicker();
      return true;
    }
    var last = nav.stack.pop();
    if (!last) return false;
    if (!keepError) state.error = "";
    nav.visit++;
    nav.view = last[0];
    nav.cursor = last[1];
    nav.top = last[2] || 0;
    emit();
    return true;
  }

  // ---- Messages: Friends, Servers and the recent chats; a server opens its text channels; then one chat ----
  function chatItems() {
    var items = [], c = state.chats;
    function add(kind, prefix, section) {
      return function (q) { var item = { id: prefix + q.id, section: section || q.category || TN("Text channels") }; item[kind] = q; items.push(item); };
    }
    if (nav.view === "channels") {
      if (state.channelsOf === nav.guild) state.channels.forEach(add("chat", "chat-"));
    } else if (c && nav.view === "friends") {
      c.friends.forEach(function (q) { add("friend", "friend-", q.status === "offline" ? TN("Offline") : TN("Online"))(q); });
    } else if (c) {
      if (nav.view === "guilds") c.servers.forEach(function (q) { items.push({ id: "guild-" + q.id, section: "", guild: q }); });
      else {
        items.push({ id: "friends", section: "" }, { id: "guilds", section: "" });
        c.recent.forEach(add("chat", "chat-", TN("Recent")));
      }
    }
    return items;
  }
  function firstItem() {
    var items = roomItems(), chats = items.filter(function (q) { return q.section === "Recent"; });
    return (chats[0] || items[0] || { id: "back" }).id;
  }
  function openList(view) {
    openView(view, "back");
    nav.cursor = firstItem();
    if (nav.cursor !== "back") nav.empty = -1;
    emit();
  }

  // The open chat. Its messages come from Discord, so it has requests of its own: a slow one
  // must not hold up the call's.
  var chat = null, SLOW = 45000;
  // What is being written, by chat id: it outlives the page. typed counts the changes to it.
  var boxes = {};
  function boxOf(id) { return boxes[id] = boxes[id] || { text: "", typed: 0, rev: 0, sending: false, error: "" }; }
  function inChat() { return nav.view === "chat" || nav.view === "message"; }
  function openChat(q) {
    chat = { id: q.id, name: q.name, server: q.server || "", guild: q.guild || "", icon: q.icon || "", canSend: q.can_send !== false,
      list: [], more: false, oldest: "", newest: null, stale: true, next: 0, loading: false, closed: false, sent: 0, turn: 0, error: "", unread: "", shown: "", read: "", tryRead: 0, box: boxOf(q.id) };
    openView("chat", "back");
    nav.empty = nav.visit;
    loadChat();
  }
  function openFriend(f) {
    if (f.chat) return openChat({ id: f.chat, name: f.name, icon: f.icon });
    if (nav.opening === nav.visit) return;
    var visit = nav.opening = nav.visit; // their first message: Discord makes the chat
    state.error = "";
    api("POST", "/api/dm", { me: meNow, user: f.id }, function (status, d) {
      if (visit !== nav.visit) return;
      nav.opening = -1;
      if (status === 200 && d && d.status === 200 && d.body && d.body.id) return openChat({ id: d.body.id, name: f.name, icon: f.icon });
      state.error = tr("Could not open this chat.");
      emit();
    }, false, SLOW);
    emit();
  }

  function older(a, b) { return a.length !== b.length ? a.length < b.length : a < b; } // message ids
  function rowOf(m) { return "msg-" + m.id; }
  // Changes with a new message, and with one edited or deleted.
  // ponytail: only the newest thirty are asked for again; older ones on show keep their text until the chat is opened again.
  function version(d) { return d.newest + "/" + d.edits; }
  // The newest messages, or with back = true those before the oldest one here.
  function loadChat(back) {
    var c = chat;
    if (!c || c.loading || c.closed) return;
    var sent = c.sent;
    c.loading = true;
    api("GET", "/api/menu/messages?channel=" + c.id + (c.guild ? "&guild=" + c.guild : "") + (back ? "&before=" + c.oldest : ""), null, function (http, d) {
      var status = http === 200 && d ? d.status : http, now = Date.now(), was = c.list;
      c.loading = false;
      if (c !== chat) return;
      if (status !== 200) {
        c.closed = status === 403 || status === 404; // no more until it is opened again
        c.error = tr(c.closed ? "You can't read this chat." : "Could not load messages.");
        c.next = now + (status === 429 ? 15000 : 10000);
        return emit();
      }
      c.error = "";
      if (back) {
        c.list = d.messages.concat(was);
        c.more = d.more;
        c.oldest = d.oldest || c.oldest;
        if (nav.view === "chat" && nav.cursor === "older" && d.messages.length) { // on from where they were
          nav.cursor = rowOf(d.messages[d.messages.length - 1]);
          nav.top = Math.max(0, d.messages.length - FEED_ROWS + 1);
        }
        return emit();
      }
      c.stale = c.sent !== sent; // sent since this was asked for: once more
      c.newest = version(d);
      c.next = now + 2000;
      merge(c, d, was);
      c.unread = d.unread ? d.last : ""; // read up to what is here, no further
      emit();
    }, false, SLOW);
    emit();
  }
  // Read once its end has been on screen: not while they are further up or in a single message.
  function markRead() {
    var c = chat;
    var id = c && c.unread;
    if (!id || c.shown !== id || c.read === id || nav.view !== "chat" || Date.now() < c.tryRead) return;
    c.tryRead = Infinity; // one at a time
    api("POST", "/api/ack", { me: meNow, channel: c.id, message: id }, function (http, d) {
      var ok = http === 200 && d && d.status >= 200 && d.status < 300;
      if (ok || (d && d.status >= 400 && d.status < 500 && d.status !== 429)) c.read = id; // refused: not again
      c.tryRead = ok ? 0 : Date.now() + 10000;
    });
  }
  function merge(c, d, was) {
    var ids = {}, now = d.messages, last = was.length ? rowOf(was[was.length - 1]) : "";
    now.forEach(function (m) { ids[m.id] = 1; });
    // Older ones stay when the two parts touch; otherwise something between them is missing.
    var keep = d.more && was.some(function (m) { return ids[m.id]; }) ? was.filter(function (m) { return older(m.id, d.oldest); }) : [];
    c.list = keep.concat(now);
    if (!keep.length) { c.more = d.more; c.oldest = d.oldest; }
    if (nav.view !== "chat") return;
    // The view follows the newest message unless they are reading further up.
    var follow = nav.cursor === last || nav.empty === nav.visit && nav.cursor === "back";
    if (follow) {
      nav.empty = -1;
      nav.cursor = c.list.length ? rowOf(c.list[c.list.length - 1]) : c.canSend ? "compose" : "back";
    }
    if (follow || nav.cursor.indexOf("msg-") !== 0 && nav.cursor !== "older") nav.top = 1e9;
  }

  // Sent once: when no answer comes it may still have arrived, so only they can send it again.
  function sendDraft(c) {
    var box = c && c.box, typed = box && box.typed, from = meNow;
    if (!c || boxes[c.id] !== box || box.sending || !c.canSend || !box.text.trim()) return; // a keyboard that closes late: not another account's
    box.sending = true;
    box.error = "";
    api("POST", "/api/send", { me: meNow, channel: c.id, content: box.text.trim(), nonce: String(Date.now()) + Math.floor(100 + Math.random() * 900) }, function (http, d) {
      var status = http === 200 && d && d.status > 0 ? d.status : 0;
      box.sending = false;
      if (boxes[c.id] !== box) return; // another account by now
      var open = chat && chat.id === c.id; // perhaps opened again since
      if (status >= 200 && status < 300) {
        if (box.typed === typed) { box.text = ""; box.rev++; }
        if (open) { chat.stale = true; chat.sent++; }
        if (open && nav.view === "chat") {
          if (nav.cursor === "send" || nav.cursor === "compose") { nav.cursor = "compose"; nav.refocus = true; }
          loadChat();
        }
        return emit();
      }
      var why = tr(!status ? "No answer. It may have been sent: check before you send it again." : status === 403 ? "You can't send messages here."
        : status === 429 ? "Too many messages. Wait a moment." : "Not sent. Try again.");
      box.error = why; // there until the next try
      if (ui.open && from === meNow && !(open && inChat())) state.error = c.name + ": " + why;
      log("send " + http + " " + status);
      emit();
    }, false, SLOW);
    emit();
  }

  function clock(at) {
    if (!at) return "";
    var d = new Date(at * 1000), now = new Date(), hh = d.getHours(), mm = (d.getMinutes() < 10 ? "0" : "") + d.getMinutes();
    var today = d.toDateString() === now.toDateString(), day = d.getDate(), month = d.getMonth() + 1;
    if (language > 1) return (today ? "" : language === 4 || language > 6 ? day + "." + (month < 10 ? "0" : "") + month + (language === 4 ? ". " : " ") : day + "/" + month + " ") + (hh < 10 ? "0" : "") + hh + ":" + mm;
    return (today ? "" : ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"][month - 1] + " " + day + ", ") + (hh % 12 || 12) + ":" + mm + (hh < 12 ? " AM" : " PM");
  }

  function adjust(id, delta) {
    var who = person(id);
    if (who) {
      who.volume = Math.max(0, Math.min(200, who.volume + delta * 5));
      save(id, "/api/voice/person", { user: id, volume: who.volume });
    } else {
      state.prefs[id] = Math.max(SETTINGS[id].min, Math.min(SETTINGS[id].min + SETTINGS[id].labels.length - 1, valueOf(id) + delta));
      save(id, "/api/prefs", pref(id));
    }
    emit();
  }
  function pref(id) {
    var body = {};
    body[id.slice(5)] = state.prefs[id];
    return forUser(body);
  }
  function forUser(body) {
    if (prefsOf !== null) body.user = prefsOf; // not for the next user when the PS5 changes them just now
    return body;
  }

  // The route and its USB device are saved together.
  function chooseDevice(id, d) {
    var now = state.audio[id.slice(5)] || { all: [] }, i, body = {}, usb = id === "pref-input" ? "usb_in_" : "usb_out_";
    for (i = 0; i < now.all.length; i++) if (sameDevice(now.all[i], d)) break;
    if (i === now.all.length) { state.error = tr("That device is no longer connected."); return; }
    now.at = i;
    if (d.choice === 4) { body[usb + "vid"] = d.vid; body[usb + "pid"] = d.pid; }
    body[id === "pref-input" ? "microphone" : "speaker"] = d.choice;
    act("/api/prefs", forUser(body));
  }
  // list: the devices the choice was made from.
  function choose(id, at, list) {
    if (fixedWhileLive(id)) return emit(); // went live elsewhere while the list was open
    if (SETTINGS[id].type === "device") chooseDevice(id, (list || devices(id)).all[at]);
    else if (id !== "status") {
      state.prefs[id] = SETTINGS[id].min + at;
      act("/api/prefs", pref(id));
    } else {
      state.status = at;
      statusAt = Date.now();
      act("/api/status", { status: ["online", "idle", "dnd", "invisible"][at] });
    }
    emit();
  }
  // A stream keeps the quality and bitrate it started with.
  function fixedWhileLive(id) { return state.live && /^pref-golive_(quality|bitrate)$/.test(id); }
  function openPicker(id) {
    if (fixedWhileLive(id)) return;
    if (nav.picker || !labelsOf(id).length) return; // the last list is still closing, or none has arrived
    nav.devices = SETTINGS[id].type === "device" ? devices(id) : null;
    clearTimeout(shutTimer);
    if (hasPicker() && refs[id] && RN.findNodeHandle(refs[id])) { nav.picker = id; nav.pickerOpen = true; nav.pickerRun++; }
    else choose(id, valueOf(id) - SETTINGS[id].min + 1 < labelsOf(id).length ? valueOf(id) - SETTINGS[id].min + 1 : 0);
    emit();
  }
  // Asks Sony's list to close. It stays mounted until onClose, because the choice may be
  // reported after the close request; the timer covers an onClose that never comes.
  var shutTimer = 0;
  function shutPicker() {
    if (!nav.pickerOpen) return;
    var run = nav.pickerRun;
    nav.pickerOpen = false;
    emit();
    clearTimeout(shutTimer);
    shutTimer = setTimeout(function () { if (nav.pickerRun === run) closePicker(); }, 1000);
  }
  function closePicker() {
    clearTimeout(shutTimer);
    nav.pickerOpen = false;
    if (!nav.picker) return;
    nav.picker = null;
    emit();
  }

  function select(id) {
    var who = person(id);
    if (who) {
      who.muted = !who.muted;
      act("/api/voice/person", { user: id, muted: who.muted });
      return emit();
    }
    switch (id) {
      case "back": case "cancel": goBack(); return;
      case "voice":
        if (state.connected) return openView("voice", "mic");
        return openView("rooms", firstRoom());
      case "rooms": return openView("rooms", startRoom());
      case "switch": return enterRoom(state.target);
      case "live":
        if (state.live) { state.live = false; act("/api/voice/broadcast", { on: false }); break; }
        return openView("live", state.connected ? "broadcast" : "rooms");
      case "settings": return openView("settings", settingIds()[0]);
      case "chat": return openList("chats");
      case "friends": case "guilds": return openList(id);
      case "older": return loadChat(true);
      case "send": return sendDraft(chat);
      case "leave": return openView("leave", "cancel");
      case "mic":
        if (state.deaf) { state.deaf = false; state.muted = false; }
        else state.muted = !state.muted;
        act("/api/voice/set", { mute: state.muted, deaf: state.deaf });
        break;
      case "ears":
        state.deaf = !state.deaf;
        act("/api/voice/set", { deaf: state.deaf });
        break;
      case "exit":
        state.connected = state.muted = state.deaf = state.live = false;
        goHome();
        act("/api/voice/leave", {});
        return;
      case "broadcast":
        state.live = true;
        goBack();
        act("/api/voice/broadcast", { on: true });
        return;
      case "again": pull(); return;
      default:
        if (id.indexOf("room-") === 0) return pickRoom(id.slice(5));
        if (id.indexOf("server-") === 0) return openServer(id.slice(7));
        if (id.indexOf("guild-") === 0) { nav.guild = id.slice(6); return openList("channels"); }
        if (id.indexOf("msg-") === 0) { nav.message = id.slice(4); nav.opened = null; return openView("message", "back"); }
        var item = LISTS[nav.view] && roomItems().filter(function (q) { return q.id === id; })[0];
        if (item && item.chat) return openChat(item.chat);
        if (item && item.friend) return openFriend(item.friend);
        if (PAGES[id]) return openView(id, rowsOf(id)[0]);
        if (SETTINGS[id] && /^(choice|device)$/.test(SETTINGS[id].type)) return openPicker(id);
        if (SETTINGS[id] && SETTINGS[id].type === "toggle") return choose(id, valueOf(id) ? 0 : 1);
    }
    emit();
  }

  // Rows on screen at once: the popup is 810 high at most, and longer lists move under the focus.
  var PEOPLE_ROWS = 3, SETTING_ROWS = 6, FEED_ROWS = 5, FEED_ROW = 104; // a name and two lines
  function roomRows(sections) { return sections > 4 ? 4 : sections > 2 ? 5 : 6; } // headings take the place of rows
  function sectionsOf(items) {
    var names = [];
    items.forEach(function (q) { if (names.indexOf(q.section) < 0) names.push(q.section); });
    return names;
  }
  // The rows around the focused one, and key handlers that move the list at its edges.
  function windowed(all, size, idOf) {
    var at = -1, i;
    for (i = 0; i < all.length; i++) if (idOf(all[i]) === nav.cursor) at = i;
    var top = Math.max(0, Math.min(nav.top, all.length - size));
    var was = nav.ids.indexOf(nav.cursor);
    if (at < 0 && was >= 0 && all.length) { // its row is gone: the one in its place
      at = Math.min(was, all.length - 1);
      nav.cursor = idOf(all[at]);
    }
    if (at >= 0) top = Math.max(at - size + 1, Math.min(at, top));
    nav.ids = all.map(idOf);
    nav.top = top;
    function move(to, by) {
      return consume(function () { nav.top = top + by; nav.cursor = idOf(all[to]); emit(); });
    }
    return all.slice(top, top + size).map(function (item, n) {
      var here = top + n, keys = {};
      if (n === size - 1 && here + 1 < all.length) keys.onDownKeyDown = move(here + 1, 1);
      if (n === 0 && here > 0) keys.onUpKeyDown = move(here - 1, -1);
      return { item: item, keys: keys, at: here };
    });
  }

  // Room under the rows for the longest help text on the page, about 40 characters a line on the
  // PS5 (long words and Cyrillic take more). Rows make way for it.
  function helpHeight(ids) {
    return 34 * ids.reduce(function (most, id) { return SETTINGS[id] ? Math.max(most, Math.ceil(tr(SETTINGS[id].help).length / (language > 1 ? 36 : 40))) : most; }, 1);
  }
  function settingRows(ids) { return Math.min(SETTING_ROWS, Math.floor((810 - 149 - helpHeight(ids)) / 82)); }
  function settingsHeight(ids) { return 149 + Math.min(settingRows(ids), ids.length) * 82 + helpHeight(ids); }
  function menuSize() {
    if (ui.broken) return {};
    var c = state.connected;
    if (PAGES[nav.view]) return { menuWidth: W, menuHeight: settingsHeight(rowsOf(nav.view)) };
    switch (nav.view) {
      case "voice": return { menuWidth: W_VOICE, menuHeight: 582 + 70 * Math.max(1, Math.min(PEOPLE_ROWS, state.people.length)) };
      case "rooms": case "server": case "chats": case "friends": case "guilds": case "channels":
        var items = roomItems(), n = sectionsOf(items).filter(Boolean).length, shown = Math.min(roomRows(n), items.length);
        return { menuWidth: W, menuHeight: items.length ? Math.max(230, 106 + Math.min(n, shown) * 48 + shown * 96) : 300 };
      case "chat": return { menuWidth: W_CHAT, menuHeight: 113 + FEED_ROWS * FEED_ROW + (chat && chat.canSend ? 105 : 60) };
      case "message": return { menuWidth: W_CHAT, menuHeight: 790 };
      case "settings": return { menuWidth: W, menuHeight: settingsHeight(settingIds()) };
      case "live": return { menuWidth: W, menuHeight: c ? 393 + 82 * (SETTINGS["pref-golive_bitrate"] ? 2 : 1) : 285 };
      case "leave": case "switch": return { menuWidth: W, menuHeight: 463 };
      default: return { menuWidth: W, menuHeight: core.up === false ? 300 : (c ? 620 : 376) + (state.error ? 60 : 0) };
    }
  }

  // ---- View layer (react-native + Sony primitives from NPXS40003's own bundle) ----
  var RN = null;
  var rnTried = false;
  function rn() {
    if (RN || rnTried) return RN;
    rnTried = true;
    // Module 1 is Sony's react-native on FW 13.00; otherwise search by shape.
    var c = g.__dcordRequire && g.__dcordRequire.c;
    var ex = c && c[1] && c[1].exports;
    var ok = function (m) { return m && m.View && m.Text && m.Image && m.StyleSheet; };
    RN = ok(ex) ? ex : findExports(function (m) {
      return has(m, "View") && has(m, "Text") && has(m, "Image") && has(m, "StyleSheet");
    });
    log("react-native " + (RN ? "ready FocusLayerPS=" + typeof RN.FocusLayerPS + " TextInput=" + typeof RN.TextInput : "NOT FOUND"));
    return RN;
  }

  var WHITE = "#f8f9ff", DIM = "#b5bbc8", GREEN = "#5ce698", LINE = "#ffffff1f";
  // The accent: the menu's own colours, or the theme's when the core sends some (src/themes.h menu).
  // All of them hold white text and icons; slider, dot and name also stand out on the dark popup.
  var OWN = { button: "#535fc5", on: "#6571d5", pill: "#5062cd", disc: "#4a5296", slider: "#919aff", dot: "#818df3", name: "#acb2ff" };
  var ACCENT = OWN;
  function wear(c) {
    ACCENT = c ? { button: c.fill, on: c.fill, pill: c.fill, disc: c.disc, slider: c.mark, dot: c.mark, name: c.mark } : OWN;
  }
  var ROW = { flexDirection: "row", alignItems: "center" };
  var refs = {};
  var focused = null;

  function mix() {
    var out = {};
    for (var i = 0; i < arguments.length; i++) {
      for (var k in arguments[i]) out[k] = arguments[i][k];
    }
    return out;
  }

  // RNPS throws on any fontSize outside FontSizePS, so snap to the nearest one.
  var FONT_ORDER = ["Size4XSmall", "Size3XSmall", "Size2XSmall", "SizeXSmall", "SizeSmall", "SizeNormal", "SizeMedium", "SizeLarge"];
  var fontCache = {};
  function font(px) {
    if (fontCache[px] !== undefined) return fontCache[px];
    var sizes = RN.FontSizePS || {};
    var best, gap = Infinity, seen = [];
    for (var i = 0; i < FONT_ORDER.length; i++) {
      var v = sizes[FONT_ORDER[i]];
      if (v === undefined) continue;
      seen.push(FONT_ORDER[i] + "=" + v);
      if (typeof v === "number" && Math.abs(v - px) < gap) { gap = Math.abs(v - px); best = v; }
    }
    if (best === undefined) best = sizes[px < 25 ? "Size2XSmall" : px < 29 ? "SizeXSmall" : "SizeNormal"];
    log("font " + px + " -> " + best + " (" + seen.join(" ") + ")");
    return (fontCache[px] = best);
  }

  function V(style) {
    var kids = Array.prototype.slice.call(arguments, 1);
    return h.apply(null, [RN.View, { style: style }].concat(kids));
  }
  // Scripts the PS5's font lacks: text_no_font in src/text_picture.h.
  var NO_FONT = /[\u0530-\u05ff\u066e-\u0dff\u0e80-\u10ff\u1200-\u1cff\u2c00-\u2dff\ua000-\uabff]/;
  // The core draws those texts, a picture for each line. By what was asked for. It keeps 512
  // pictures, the overlay's too: the texts not shown for longest are asked for again.
  var drawings = {}, asks = [], turn = 0;
  function ask(a) { if (asks.push(a) === 1) setTimeout(askDrawings, 0); }
  function askDrawings() {
    var all = asks, set = drawings, ids = Object.keys(drawings).sort(function (a, b) { return drawings[b].seen - drawings[a].seen; }), kept = 0;
    asks = [];
    ids.forEach(function (id) {
      kept += (drawings[id].lines || [0]).length;
      if (kept > 250 && (drawings[id].lines || drawings[id].failed)) delete drawings[id];
    });
    while (all.length) (function (some) {
      api("POST", "/api/menu/text", { me: meNow, texts: some.map(function (a) { return a.ask; }) }, function (http, d) {
        if (set !== drawings) return; // another account, or closed since
        some.forEach(function (a, i) {
          a.lines = http === 200 && d && d.texts && d.texts[i] || null;
          a.failed = !a.lines && (http === 200 || !!a.again);
          a.loaded = {};
          if (!a.lines && !a.failed) { a.again = true; ask(a); } // no answer: once more
        });
        emit();
      }, false, SLOW);
    })(all.splice(0, handful(all)));
  }
  function handful(all) { // the core takes 16 KB at once
    for (var n = 0, size = 0; n < all.length && n < 16; n++) {
      size += all[n].ask.text.length * 3 + 100;
      if (n && size > 9000) break;
    }
    return n;
  }
  // n lines at most, each no wider than width.
  function drawn(text, size, style, n, width) {
    style = mix({}, style);
    text = text.slice(0, n * 200).replace(/[\ud800-\udbff]$/, "");
    var px = font(size), color = style.color || WHITE, bold = style.fontWeight === "bold", tall = Math.floor(px * 9 / 5);
    var id = [px, color, bold, n, width, text].join("|"), a = drawings[id];
    if (!a) {
      a = drawings[id] = { ask: { text: text, size: px, bold: bold, color: parseInt(color.slice(1, 7), 16), width: width, lines: n } };
      ask(a);
    }
    a.seen = ++turn;
    if (a.failed) return null;
    delete style.color; delete style.fontWeight;
    // The pictures are higher than a line is: low letters reach into the next one.
    var pitch = Math.round(px * 1.35), shown = a.lines;
    return h(RN.View, { accessibilityLabel: text, style: mix({ height: tall + pitch * ((a.lines || [0]).length - 1), marginBottom: pitch - tall, overflow: "hidden", flexShrink: 1 }, style) },
      (a.lines || []).map(function (line, i) {
        return h(RN.Image, { key: i, source: { uri: "/user/data/dcord/overlay/tx/" + line.file + ".png" }, style: { width: line.width, height: tall, marginBottom: pitch - tall },
          onLoad: function () { // all there: if the core removes them later, that is a new time
            if (a.lines !== shown) return;
            a.loaded[i] = true; // by line: two equal messages share these pictures
            if (Object.keys(a.loaded).length === shown.length) a.again = false;
          },
          onError: function () { // the core removed it: drawn again, once
            if (a.lines !== shown || drawings[id] !== a) return;
            a.lines = null;
            a.failed = a.again;
            a.again = true;
            if (!a.failed) ask(a);
            emit();
          } });
      }));
  }
  // room: about how wide the place for a name is; its picture ends there with dots.
  function T(text, size, style, room) {
    var picture = NO_FONT.test(text) && drawn(text, size || 30, style, 1, room || 600);
    if (picture) return picture;
    return h(RN.Text, { style: mix({ color: WHITE, fontSize: font(size || 30) }, style), numberOfLines: 1 }, text);
  }
  function P(name, size, style) {
    return h(RN.Image, { source: { uri: ASSETS + name + ".png" }, style: mix({ width: size, height: size }, style) });
  }
  function spacer() { return V({ flex: 1 }); }
  function hr(style) { return V(mix({ height: 1, backgroundColor: LINE }, style)); }

  // Key handlers return false to consume the press (Sony's own convention).
  function consume(fn) {
    return function (e) {
      try { fn(e); } catch (err) { log("key: " + err); }
      return false;
    };
  }

  // Every focusable thing. The PS5 draws its own focus ring around it.
  function tap(id, label, style, extra) {
    var kids = Array.prototype.slice.call(arguments, 4);
    return h.apply(null, [RN.View, mix({
      key: id,
      name: "dcord-" + id,
      testID: "dcord-" + id,
      ref: function (node) { refs[id] = node; },
      focusable: true,
      accessibilityLabel: label,
      onFocus: function () {
        focused = id;
        if (id !== "back") nav.empty = -1;
        if (nav.cursor === id) return;
        nav.cursor = id;
        if (nav.view === "settings" || PAGES[nav.view]) emit(); // the help line follows focus
      },
      onPress: function () { select(id); },
      style: mix({ borderRadius: 8 }, style)
    }, extra)].concat(kids));
  }

  // The button row has a gap at its centre, so moving onto it from a full-width row is
  // unreliable without naming the target.
  function toMute(way) {
    var focus = {};
    focus[way + "Candidate"] = "dcord-mic";
    return { focusCustomSettings: focus };
  }

  // underTiles: first row below the button row, see toMute.
  function slideKeys(change, underTiles) {
    return {
      focusCustomSettings: mix({ canMoveLeft: false, canMoveRight: false }, underTiles ? { upCandidate: "dcord-mic" } : null),
      onLeftKeyDown: consume(function () { change(-1); }),
      onRightKeyDown: consume(function () { change(1); })
    };
  }

  function Wave() {
    var tick = React.useState(0);
    React.useEffect(function () {
      var t = setInterval(function () { tick[1](function (n) { return n + 1; }); }, 220);
      return function () { clearInterval(t); };
    }, []);
    var bars = [];
    for (var i = 0; i < 3; i++) {
      bars.push(h(RN.View, { key: i, style: { width: 5, height: 10 + ((tick[0] + i * 2) % 4) * 5, marginRight: 3, borderRadius: 2, backgroundColor: "#4be58c" } }));
    }
    return V(mix(ROW, { height: 30, marginLeft: 10 }), bars);
  }

  function Duration() {
    var tick = React.useState(0);
    React.useEffect(function () {
      var t = setInterval(function () { tick[1](function (n) { return n + 1; }); }, 1000);
      return function () { clearInterval(t); };
    }, []);
    if (!state.joinedAt || state.joining) return T(tr("Connecting"), 23, { color: DIM });
    var s = Math.max(0, Math.floor((Date.now() - state.joinedAt) / 1000));
    return T(Math.floor(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + (s % 60), 25, { color: "#e1e5ed" });
  }

  function initial(name, size) {
    return V({ width: size, height: size, borderRadius: size / 2, alignItems: "center", justifyContent: "center", backgroundColor: ACCENT.disc }, T((/^[\ud800-\udbff][\udc00-\udfff]|\S/.exec(name) || ["?"])[0].toUpperCase(), size > 60 ? 30 : 24));
  }
  function avatar(p, size) {
    var talking = p.talking, inner = size - (talking ? 8 : 0);
    return V({
      width: size, height: size, borderRadius: size / 2, alignItems: "center", justifyContent: "center",
      backgroundColor: talking ? "#40d678" : "transparent"
    }, p.avatar ? picture(p.avatar, inner) : initial(p.name, inner));
  }
  // Fetched and cut round by the core.
  function picture(file, size) {
    return h(RN.Image, { source: { uri: "/user/data/dcord/overlay/av/" + file + ".png" }, style: { width: size, height: size, borderRadius: size / 2 } });
  }
  function roomIcon(r, size) { return r.icon ? picture(r.icon, size) : initial(r.guild && r.server || r.name, size); }
  // Overlapping pictures, and how many more there are.
  function faces(people, show, size, total) {
    var out = people.slice(0, show).map(function (p, i) {
      return h(RN.View, { key: i, style: { marginLeft: i ? -Math.round(size / 5.6) : 0 } }, avatar(p, size));
    });
    return V(ROW, out, total > out.length ? T((out.length ? "+" : "") + (total - out.length), 23, { color: DIM, marginLeft: 10 }) : null);
  }


  function status() {
    var text = core.up !== false && !state.connected ? valueText("status") : tr(core.up === false ? "Offline" : state.joining ? "Connecting" : state.live ? "Live" : state.deaf ? "Deafened" : state.muted ? "Muted" : "Connected");
    return V(ROW, statusMark(18, { marginRight: 13 }),
      T(text, 25, { color: "#e1e5ed" }));
  }

  function header(title, after, back, height, margin, art) {
    return V(mix(ROW, { height: height || 85, marginHorizontal: margin === undefined ? 29 : margin, borderBottomWidth: 1, borderColor: "#ffffff27" }),
      back ? tap("back", tr("Back"), { width: 48, height: 48, marginLeft: -8, marginRight: 8, alignItems: "center", justifyContent: "center" }, null, P("back", 34)) : null,
      art ? V({ marginRight: 16 }, art) : P("dcord", 58, { marginRight: 16 }), V({ flex: 1 }, T(title, 31, null, inChat() ? after ? 380 : 800 : after ? 300 : 440)), after ? V({ marginLeft: 16 }, after) : null);
  }

  function row(id, glyph, text, after, extra, height, last) {
    return tap(id, text, mix(ROW, { height: height || 89, paddingHorizontal: 20 }), extra,
      glyph ? P(glyph, 36, { marginRight: 31 }) : null, T(text, 30), spacer(), after,
      last ? null : hr({ position: "absolute", left: glyph ? 88 : 20, right: 16, bottom: 0 }));
  }

  function primary(id, text, danger) {
    return tap(id, text, { height: 61, marginTop: 16, alignItems: "center", justifyContent: "center", backgroundColor: danger ? "#953d4c" : id === "cancel" ? "#ffffff1c" : ACCENT.button }, null, T(text, 26));
  }

  function identity(height, r) {
    r = r || here();
    return V(mix(ROW, { height: height || 108, paddingHorizontal: 30 }), roomIcon(r, 72),
      V({ marginLeft: 22, flex: 1 }, T(r.name, 32, null, 500), T(r.server, 23, { color: DIM }, 500)));
  }

  function note(text) {
    return h(RN.Text, { style: { color: "#bec4d0", fontSize: font(23), marginHorizontal: 37, marginTop: 20 } }, text);
  }

  function pad() {
    return h.apply(null, [RN.View, { style: { paddingHorizontal: 14, paddingTop: 9 } }].concat(Array.prototype.slice.call(arguments)));
  }

  function micRow() { return [micOff() ? "muted" : "mic", tr(micOff() ? "Unmute" : "Mute")]; }

  function pill(n, color) {
    return V({ minWidth: 44, height: 38, borderRadius: 19, paddingHorizontal: 12, alignItems: "center", justifyContent: "center", backgroundColor: color || ACCENT.pill }, T(n > 99 ? "99+" : String(n), 24));
  }

  function home() {
    if (core.up === false) return [header("Dcord", status()), note(tr("Dcord is not running. Open the Dcord app to start it.")), pad(primary("again", tr("Check Again")))];
    var badge = state.waiting ? pill(state.waiting) : null;
    var top;
    var rooms = row("rooms", "rooms", tr("Rooms"), T(state.loaded ? Tf("{0} live", state.roomsLive) : "", 23, { color: DIM }), state.connected ? toMute("up") : null, 84);
    if (state.connected) {
      var call = here();
      top = [tap("voice", call.name + ", " + call.server, mix(ROW, { height: 122, paddingHorizontal: 20 }), toMute("down"),
        roomIcon(call, 82), V({ marginLeft: 27, marginRight: 16, flex: 1 }, T(call.name, 30, null, 220), T(call.server, 23, { color: DIM }, 220)), faces(state.people, 4, 62, state.people.length)),
        h(RN.View, { key: "actions" }, callTiles()),
        rooms];
    } else top = [rooms];
    return [header("Dcord", status()),
      pad(top, row("chat", "chat", tr("Messages"), badge, null, 84), row("settings", "settings", tr("Settings"), null, null, 84, true)), state.error ? note(state.error) : null];
  }

  function tile(id, glyph, text, on, red) {
    return tap(id, text, { flex: 1, height: 116, marginHorizontal: 4, alignItems: "center", justifyContent: "center" }, null,
      V({ width: 66, height: 66, borderRadius: 33, alignItems: "center", justifyContent: "center", marginBottom: 5, backgroundColor: on ? ACCENT.on : "#ffffff16" }, P(glyph, 36)),
      T(text, 23, red ? { color: "#ff8585" } : null));
  }

  // Same four actions, same order, on home and in the call.
  function callTiles() {
    return V({ flexDirection: "row", paddingVertical: 6 },
      tile("mic", micRow()[0], micRow()[1], micOff()),
      tile("ears", state.deaf ? "deaf" : "headset", tr(state.deaf ? "Undeafen" : "Deafen"), state.deaf),
      tile("live", "live", tr(state.live ? "Stop" : "Go Live"), state.live),
      tile("leave", "leave", tr("Leave"), false, true));
  }

  function track(value, dim, max) {
    var left = value * 100 / (max || 200) + "%";
    return V({ flex: 1, height: 26, justifyContent: "center", marginHorizontal: 14, opacity: dim ? 0.62 : 1 },
      V({ height: 6, borderRadius: 3, backgroundColor: "#ffffff36" }, V({ width: left, height: 6, borderRadius: 3, backgroundColor: ACCENT.slider })),
      V({ position: "absolute", left: left, top: 2, marginLeft: -11, width: 22, height: 22, borderRadius: 11, backgroundColor: "#ffffff" }));
  }

  function percent(value) { return T(value + "%", 26, { width: 84, textAlign: "right" }); }

  function personRow(p, keys, first) {
    return tap(p.id, p.name + ", " + tr("Volume") + " " + p.volume + "%" + (p.muted ? ", " + tr("Muted") : ""), mix(ROW, { height: 70, paddingLeft: 20, paddingRight: 14 }),
      mix(slideKeys(function (d) { adjust(p.id, d); }, first), keys),
      avatar(p, 56), V(mix(ROW, { width: 132, marginLeft: 16 }), T(p.name, 26, { flexShrink: 1 }, p.micOff ? 100 : 132), p.micOff ? P("muted", 24, { marginLeft: 8 }) : null),
      track(p.volume, p.muted), percent(p.volume), P(p.muted ? "speaker-off" : "speaker", 32, { marginLeft: 22 }));
  }

  function levelRow(id, glyph, text, width, keys) {
    var set = SETTINGS[id];
    if (!set) return null; // the list has not arrived yet
    return tap(id, text + " " + valueText(id), mix(ROW, width ? { height: 82, paddingHorizontal: 20 } : { height: 70, paddingLeft: 16, paddingRight: 14 }),
      mix(slideKeys(function (d) { adjust(id, d); }, !width && id === "pref-call_volume" && !state.people.length), { onPress: function () {} }, keys),
      glyph ? P(glyph, 32, { marginRight: 16 }) : null, T(text, width ? 30 : 26, { width: width || (language > 1 ? 224 : 158) }), track(valueOf(id) - set.min, false, set.labels.length - 1), T(valueText(id), 26, { width: 84, textAlign: "right" }));
  }

  function voice() {
    var people = windowed(state.people, PEOPLE_ROWS, function (p) { return p.id; }).map(function (w) { return personRow(w.item, w.keys, w.at === 0); });
    if (!people.length) people = V({ height: 70, justifyContent: "center", paddingHorizontal: 20 }, T(tr("Nobody else is here yet"), 26, { color: DIM }));
    return [
      header(tr("Voice Chat"), state.error ? T(state.error, 23, { color: "#ff9292" }) : V(ROW, talking() ? h(Wave, {}) : null, V({ width: 10 }), h(Duration, {})), true, 72),
      identity(94),
      V({ paddingHorizontal: 15 }, callTiles()),
      hr({ marginHorizontal: 14, marginTop: 12 }),
      V({ paddingHorizontal: 14, paddingVertical: 6 }, people),
      hr({ marginHorizontal: 14 }),
      pad(levelRow("pref-call_volume", "speaker", tr("Call Volume")), levelRow("pref-mic_gain", "mic", tr("Mic Volume")),
        row("chat", "chat", tr("Messages"), P("next", 34), null, 82, true))
    ];
  }

  function listRow(id, label, icon, title, sub, after, keys, last) {
    return tap(id, label, mix(ROW, { height: 96, paddingHorizontal: 20 }), keys,
      V({ width: 56, marginRight: 20, alignItems: "center" }, icon),
      V({ flex: 1 }, T(title, 30, null, after ? 360 : 530), typeof sub === "string" ? T(sub, 23, { color: DIM }, after ? 360 : 530) : sub),
      after ? V({ marginLeft: 16 }, after) : null,
      last ? null : hr({ position: "absolute", left: 96, right: 16, bottom: 0 }));
  }
  function roomRow(q, keys, last) {
    var mine = inRoom(q), who = q.names || tr(mine ? "You" : "Empty");
    if (nav.view === "rooms" && q.guild) who = q.server + "  \u00b7  " + who;
    return listRow("room-" + q.id, q.name + ", " + who, !q.guild ? q.icon ? picture(q.icon, 56) : P("headset", 36) : nav.view === "rooms" ? roomIcon(q, 56) : P(mine ? "rooms-green" : "rooms", 36), q.name,
      mine ? V(ROW, T(tr("In call"), 23, { color: GREEN, marginRight: 9 }), V({ flex: 1 }, T("\u00b7  " + who, 23, { color: DIM }, 260))) : who,
      isLive(q) ? faces(q.faces, 3, 40, q.count - (mine ? 1 : 0)) : null, keys, last);
  }
  function serverRow(q, keys, last) {
    var mine = state.connected && state.guild === q.id, n = q.rooms.length;
    var sub = Tn("{0} voice channel", "{0} voice channels", n), on = Tf("{0} live", q.live);
    return listRow("server-" + q.id, q.name + ", " + sub + (q.live ? ", " + on : ""), roomIcon({ icon: q.icon, name: q.name }, 56), q.name, sub,
      V(ROW, mine || q.live ? T(mine ? tr("In call") : on, 23, { color: GREEN, marginRight: 14 }) : null, P("next", 34)), keys, last);
  }

  function roomList(title, art) {
    var out = [], was = null, items = roomItems(), list = windowed(items, roomRows(sectionsOf(items).filter(Boolean).length), function (q) { return q.id; });
    list.forEach(function (w, i) {
      var q = w.item, last = i === list.length - 1;
      if (q.section && q.section !== was) out.push(h(RN.View, { key: q.section, style: { height: 48, justifyContent: "flex-end", paddingHorizontal: 20, paddingBottom: 6 } },
        T(q.chat && q.chat.category ? q.section : tr(q.section), 23, { color: q.section === "Live now" ? GREEN : DIM })));
      was = q.section;
      out.push((q.server ? serverRow : q.room ? roomRow : q.chat ? chatRow : q.friend ? friendRow : q.guild ? guildRow : q.id === "friends" ? friendsRow : guildsRow)(q.server || q.room || q.chat || q.friend || q.guild, w.keys, last));
    });
    // A row that moved to another place keeps its highlight here but loses the real focus.
    var order = list.map(function (w) { return w.item.section + w.item.id; }).join();
    if (order !== nav.order) nav.refocus = true;
    nav.order = order;
    if (!list.length) out = note(tr(empty()));
    return [header(title, join.room || nav.opening === nav.visit ? T(tr(join.room ? "Joining\u2026" : "Opening\u2026"), 23, { color: DIM }) : state.error ? T(state.error, 23, { color: "#ff9292" }) : null, true, 0, undefined, art), pad(out)];
  }
  function empty() {
    switch (nav.view) {
      case "chats": return state.chats ? TN("No chats yet.") : TN("Loading messages\u2026");
      case "friends": return state.chats ? TN("No friends yet.") : TN("Loading friends\u2026");
      case "guilds": return state.chats ? TN("No servers yet.") : TN("Loading servers\u2026");
      case "channels": return state.channelsOf === nav.guild ? TN("No text channels.") : TN("Loading channels\u2026");
    }
    return state.ready ? TN("No voice channels to join.") : TN("Loading rooms\u2026");
  }
  function rooms() { return roomList(tr("Rooms")); }
  function server() {
    var s = serverById(nav.server);
    return roomList(s ? s.name : tr("Server"), s && roomIcon({ icon: s.icon, name: s.name }, 52));
  }

  // Square jumps to the next section of the list, and from the last one to the top.
  function jumpRooms() {
    var items = roomItems(), names = sectionsOf(items);
    var here = items.filter(function (q) { return q.id === nav.cursor; })[0];
    var next = names[(here ? names.indexOf(here.section) + 1 : 0) % names.length];
    for (var i = 0; i < items.length; i++) {
      if (items[i].section !== next) continue;
      nav.cursor = items[i].id;
      nav.top = i; // its section starts the page
      return emit();
    }
  }

  function settingRow(id, last, keys) {
    var set = SETTINGS[id];
    if (!set) return null;
    if (set.type === "slider") return levelRow(id, null, tr(set.title), language > 1 ? 264 : 236, keys);
    var on = valueOf(id) !== 0, text = fixedWhileLive(id) ? tr("Live now") : valueText(id), title = tr(set.title);
    if (set.type === "toggle") {
      return row(id, null, title, V({ width: 60, height: 34, borderRadius: 17, padding: 4, alignItems: on ? "flex-end" : "flex-start", backgroundColor: on ? ACCENT.on : "#ffffff40" },
        V({ width: 26, height: 26, borderRadius: 13, backgroundColor: "#ffffff" })), mix({ accessibilityLabel: title + ", " + tr(on ? "On" : "Off") }, keys), 82, last);
    }
    return row(id, null, title, T(text, 23, { color: DIM, maxWidth: 420 }, 420), mix({ accessibilityLabel: title + ", " + text }, keys), 82, last);
  }

  // Sony's own list, set up the way its DropdownPS does it: over the row's value, with a
  // check mark on the current choice.
  function hasPicker() {
    return !!(RN && RN.PopupMenuPS && RN.MenuListItemPS && RN.MenuListItemPS.Selectable && RN.findNodeHandle);
  }
  function picker() {
    var id = nav.picker;
    if (!id) return null;
    var target = refs[id] && RN.findNodeHandle(refs[id]);
    // Late events of an earlier list must not touch this one.
    var run = nav.pickerRun;
    function mine(f) { return function (e) { if (nav.pickerRun === run) f(e); }; }
    if (!target) { setTimeout(mine(closePicker), 0); return null; } // its row is gone
    var names = labelsOf(id), list = nav.devices, chosen = Math.min(valueOf(id) - SETTINGS[id].min, names.length - 1);
    return h(RN.PopupMenuPS, {
      key: "picker-" + run,
      testID: "dcord-picker",
      open: nav.pickerOpen,
      animationType: "dropdown",
      menuStyle: { menuPosition: "center", verticalAlign: "center", horizontalAlign: "right", collision: "fit", verticalOffset: 0 },
      style: { minWidth: 280, maxWidth: 560 },
      targetComponent: target,
      initialFocusItem: { sectionIndex: 0, itemIndex: chosen },
      soundEffectsEnabled: true,
      contextItems: names.map(function (name, i) { // two headsets can have the same name
        return h(RN.MenuListItemPS.Selectable, { key: i, value: i, label: name, checked: i === chosen });
      }),
      onItemSelect: mine(function (e) {
        var at = e && e.nativeEvent ? e.nativeEvent.position : -1;
        if (names[at] !== undefined) choose(id, at, list);
        shutPicker();
      }),
      onRequestClose: mine(shutPicker),
      onClose: mine(closePicker)
    });
  }

  // The PS5's own audio goes through the overlay.
  function needsOverlay(id) {
    var d = SETTINGS[id].type === "device" && devices(id).all[valueOf(id)];
    return d && d.choice === 1 && /^(off|stopped)$/.test(state.audio.overlay);
  }
  function help() {
    var id = nav.cursor;
    return state.error ? note(state.error) : !SETTINGS[id] ? null : note(needsOverlay(id) ? tr("TV / Controller needs the overlay. Load it in the Dcord app first.") : tr(SETTINGS[id].help));
  }

  function settingIds() { return Object.keys(PAGES).concat(SINGLES, "status"); }
  function settings() {
    var ids = settingIds();
    return [header(tr("Settings"), null, true), pad(windowed(ids, settingRows(ids), function (id) { return id; }).map(function (w) {
      var id = w.item, page = PAGES[id], last = w.at === ids.length - 1;
      return page ? row(id, page.glyph, tr(page.title), P("next", 34), w.keys, 82, last) : settingRow(id, last, w.keys);
    })), help()];
  }

  function settingsPage() {
    var page = PAGES[nav.view], rows = rowsOf(nav.view);
    return [header(tr(page.title), null, true),
      pad(windowed(rows, settingRows(rows), function (id) { return id; }).map(function (w) { return settingRow(w.item, w.at === rows.length - 1, w.keys); })), help()];
  }

  function live() {
    if (!state.connected) return [header(tr("Go Live"), null, true), note(tr("Join a room to share your game.")), pad(primary("rooms", tr("Browse Rooms")))];
    return [header(tr("Go Live"), status(), true), identity(),
      pad(settingRow("pref-golive_quality"), settingRow("pref-golive_bitrate", true), primary("broadcast", tr("Start Streaming"))),
      note(state.prefs["pref-golive_quality"] ? tr("Higher quality may need Discord Nitro.") : Tf("Share your game with everyone in {0}.", here().name))];
  }

  function leave() {
    return [header(tr("Leave Voice Chat"), null, true), identity(),
      note(tr(state.live ? "Leaving also ends your stream." : "You can join again from Rooms.")),
      pad(primary("cancel", tr("Stay")), primary("exit", tr("Leave"), true))];
  }

  function switchCall() {
    return [header(tr("Switch calls?"), null, true), identity(0, state.target),
      note(state.live ? Tf("You will leave {0} and your stream will end.", here().name) : Tf("You will leave {0}.", here().name)),
      pad(primary("cancel", tr("Stay")), primary("switch", tr("Switch")))];
  }

  function mark(q) { return q.mentions ? pill(q.mentions, "#d83c3e") : q.unread ? V({ width: 14, height: 14, borderRadius: 7, backgroundColor: ACCENT.dot }) : null; }
  function chatRow(q, keys, last) {
    var inServer = nav.view === "channels", name = (q.guild ? "#" : "") + q.name, sub = inServer ? null : serverOf(q) || tr("Direct message");
    return listRow("chat-" + q.id, name + (sub ? ", " + sub : "") + (q.unread || q.mentions ? ", " + tr("Unread") : ""), inServer ? P("hash", 36) : roomIcon(q, 56), inServer ? q.name : name,
      sub || (q.can_send ? null : tr("Read only")), mark(q), keys, last);
  }
  var SEEN = { online: TN("Online"), idle: TN("Idle"), dnd: TN("Do Not Disturb"), offline: TN("Offline") };
  function friendRow(q, keys, last) {
    var sub = q.game ? Tf("Playing {0}", q.game) : tr(SEEN[q.status] || "Online");
    return listRow("friend-" + q.id, q.name + ", " + sub, V({ width: 56, height: 56 }, roomIcon(q, 56), P("status-" + (SEEN[q.status] ? q.status : "online"), 18, { position: "absolute", right: 0, bottom: 0 })), q.name, sub, null, keys, last);
  }
  function friendsRow(q, keys, last) {
    var list = state.chats.friends, on = list.filter(function (f) { return f.status !== "offline"; }), sub = Tf("{0} online", on.length);
    return listRow("friends", tr("Friends") + ", " + sub, P("chat", 36), tr("Friends"), sub, V(ROW, faces(on.map(function (f) { return { name: f.name, avatar: f.icon }; }), 3, 40, on.length), P("next", 34, { marginLeft: 14 })), keys, last);
  }
  function guildsRow(q, keys, last) {
    var list = state.chats.servers, mentions = 0, unread = false;
    list.forEach(function (s) { mentions += s.mentions; unread = unread || s.unread; });
    return listRow("guilds", tr("Servers") + ", " + list.length, P("hash", 36), tr("Servers"), Tn("{0} server", "{0} servers", list.length), V(ROW, mark({ mentions: mentions, unread: unread }), P("next", 34, { marginLeft: 14 })), keys, last);
  }
  function guildRow(q, keys, last) {
    return listRow("guild-" + q.id, q.name + (q.unread || q.mentions ? ", " + tr("Unread") : ""), roomIcon(q, 56), q.name, Tn("{0} channel", "{0} channels", q.channels),
      V(ROW, mark(q), P("next", 34, { marginLeft: 14 })), keys, last);
  }
  function chats() { return roomList(tr("Messages")); }
  function friends() { return roomList(tr("Friends")); }
  function guilds() { return roomList(tr("Servers")); }
  function channels() {
    var s = state.chats && state.chats.servers.filter(function (q) { return q.id === nav.guild; })[0];
    return roomList(s ? s.name : tr("Server"), s && roomIcon(s, 52));
  }

  // Bound to one chat: what is typed or sent here never goes to another.
  function Composer(props) {
    var c = props.chat;
    if (!RN.TextInput) return null;
    return V(mix(ROW, { flex: 1, height: 74, paddingHorizontal: 20, borderRadius: 10, borderWidth: 1, borderColor: "#ffffff24", backgroundColor: "#ffffff0d" }), h(RN.TextInput, {
      name: "dcord-compose",
      testID: "dcord-compose",
      ref: function (node) { refs.compose = node; },
      onFocus: function () { focused = nav.cursor = "compose"; },
      style: { flex: 1, height: 56, fontSize: font(26), color: WHITE },
      placeholder: Tf("Message {0}", (c.guild ? "#" : "") + c.name),
      accessibilityLabel: tr("Message"),
      defaultValue: c.box.text,
      maxLength: 2000,
      onChangeText: function (text) { if (text !== c.box.text) { c.box.text = text; c.box.typed++; } },
      onSubmitEditing: function () { sendDraft(c); }
    }));
  }

  function lines(text, n, size, width) {
    var picture = NO_FONT.test(text) && drawn(text, size, null, n, width);
    if (picture) return picture;
    return h(RN.Text, { style: { color: WHITE, fontSize: font(size) }, numberOfLines: n }, text);
  }
  function messageRow(m, keys) {
    return tap(rowOf(m), m.name + ": " + m.text, { flexDirection: "row", height: FEED_ROW, paddingHorizontal: 14, paddingTop: 4, backgroundColor: m.mention ? "#faa61a22" : "transparent" }, keys,
      V({ marginTop: 5, marginRight: 20 }, avatar({ name: m.name, avatar: m.icon }, 56)),
      V({ flex: 1 }, V(ROW, T(m.name, 24, { color: m.self ? "#6de6b0" : ACCENT.name, fontWeight: "bold" }), T(clock(m.at), 22, { color: DIM, marginLeft: 14 })), lines(m.text.replace(/\s*\n\s*/g, " "), 2, 24, W_CHAT - 132)));
  }
  function chatPage() {
    var c = chat;
    if (!c) return [header(tr("Messages"), null, true)];
    var rows = (c.more && !c.closed ? [null] : []).concat(c.list);
    var list = windowed(rows, FEED_ROWS, function (m) { return m ? rowOf(m) : "older"; });
    c.shown = nav.top + FEED_ROWS >= rows.length ? c.unread : "";
    // As in the lists: a message that moved loses the real focus. The box and Send stay where they are.
    var order = list.map(function (w) { return w.item ? rowOf(w.item) : "older"; }).join();
    if (order !== nav.order && (nav.cursor === "older" || nav.cursor.indexOf("msg-") === 0)) nav.refocus = true;
    nav.order = order;
    var feed = list.map(function (w) {
      return w.item ? messageRow(w.item, w.keys)
        : tap("older", tr("Show older messages"), { height: FEED_ROW, alignItems: "center", justifyContent: "center" }, w.keys, T(tr(c.loading ? "Loading\u2026" : "Show older messages"), 26, { color: DIM }));
    });
    var wrong = c.box.error || c.error;
    var says = wrong ? T(wrong, 23, { color: "#ff9292" }) : c.server ? T(serverOf(c), 23, { color: DIM }) : null;
    return [header((c.guild ? "#" : "") + c.name, says, true, 0, undefined, roomIcon(c, 52)),
      h(RN.View, { key: "feed", style: { height: FEED_ROWS * FEED_ROW + 9, paddingTop: 9, paddingHorizontal: 14, justifyContent: "flex-end" } },
        rows.length ? feed : T(tr(c.newest === null ? c.error ? "" : "Loading messages\u2026" : "No messages yet."), 26, { color: DIM, marginLeft: 23, marginBottom: 20 })),
      c.canSend ? h(RN.View, { key: "write", style: { paddingHorizontal: 28, paddingTop: 10 } },
        V(ROW, h(Composer, { key: c.id + ":" + c.box.rev, chat: c }),
          tap("send", tr("Send"), mix(ROW, { height: 74, marginLeft: 14, paddingHorizontal: 24, backgroundColor: ACCENT.button }), null, c.box.sending ? T(tr("Sending\u2026"), 26) : P("send", 34))))
        : h(RN.View, { key: "write" }, note(tr("You can't send messages in this channel.")))];
  }
  // ponytail: one page of text; a message longer than that is cut off.
  function message() {
    var m = chat && chat.list.filter(function (q) { return q.id === nav.message; })[0];
    if (m) nav.opened = m;
    // The list lets go of it when much is new: gone only if the part we do hold should have it.
    else if (chat && chat.more && older(nav.message, chat.oldest)) m = nav.opened;
    else if (chat) nav.opened = null; // deleted: it stays so when the list moves on
    return [header(m ? m.name : tr("Message"), m ? T(clock(m.at), 23, { color: DIM }) : null, true, 0, undefined, m && avatar({ name: m.name, avatar: m.icon }, 52)),
      V({ paddingHorizontal: 37, paddingTop: 20 }, lines(m ? m.text : tr("This message was deleted."), 20, 23, W_CHAT - 74))];
  }

  var VIEWS = { home: home, voice: voice, rooms: rooms, server: server, chats: chats, friends: friends, guilds: guilds, channels: channels, chat: chatPage, message: message, settings: settings, live: live, leave: leave, "switch": switchCall };

  // Focus the wanted item, or the first mounted one if it no longer exists
  // (for example "join" after joining). Never leave the D-pad without a target.
  function focusItem(id) {
    if (!refs[id]) {
      id = refs.back ? "back" : id;
      for (var k in refs) {
        if (refs[k] && k !== "back") { id = k; break; }
      }
    }
    // Runs from timers, outside React's error boundaries.
    try { if (refs[id]) refs[id].focus(); } catch (e) { log("focus " + id + ": " + e); }
  }

  function isRepeat(e) { return !!e && (e.keyEventType === "Repeat" || e.repeat === true); }

  function DcordMenu() {
    useModel();
    var view = nav.view;
    // Reopening always starts on the home view, like the mockup.
    React.useEffect(function () {
      ui.open = true;
      return function () { ui.open = false; era++; join.room = null; drawings = {}; asks = []; goHome(); };
    }, []);
    // Runs whenever rows can appear or disappear. The second attempt covers the
    // popup's open animation and only acts if nothing took focus.
    React.useEffect(function () {
      if (nav.picker) return; // Sony's list has the focus
      if (focused === "compose" && refs.compose) return; // typing goes on when a call ends
      focused = null;
      var a = setTimeout(function () { focusItem(nav.cursor); }, 0);
      var b = setTimeout(function () { if (focused === null) focusItem(nav.cursor); }, 260);
      return function () { clearTimeout(a); clearTimeout(b); };
    }, [view, state.connected, nav.picker, core.up]);
    // Lists change under the focus: the focus follows the cursor.
    React.useEffect(function () {
      if (nav.cursor !== drawn) return; // a key moved it since: its row comes with the next drawing
      if (!nav.picker && focused !== null && (focused !== nav.cursor || nav.refocus)) focusItem(nav.cursor);
      else if (!nav.picker && !refs[nav.cursor]) focusItem(nav.cursor);
      nav.refocus = false;
    });
    // Every second while the menu is open.
    React.useEffect(function () {
      sync();
      var t = setInterval(function () { sync(); }, 1000);
      return function () { clearInterval(t); };
    }, []);

    var page = (VIEWS[view] || settingsPage)(), drawn = nav.cursor; // a list may move the cursor
    var size = menuSize();
    var Layer = RN.FocusLayerPS || RN.View;
    return h(Layer, {
      // No background or border: Sony's popup already draws the rounded panel.
      style: { width: size.menuWidth, height: size.menuHeight },
      focusInBehavior: { type: "lastFocusedItem", initialFocusItem: "dcord-" + nav.cursor }
    }, h.apply(null, [RN.View, {
      key: view,
      style: { flex: 1 },
      onBackKeyDown: function (e) {
        if (isRepeat(e)) return false;
        return !goBack(); // true lets Sony's popup handle Circle and close
      },
      onSquareKeyDown: function (e) {
        if (!LISTS[nav.view]) return true;
        if (isRepeat(e)) return false;
        jumpRooms();
        return false;
      }
    }].concat(page)), picker());
  }

  // Native list used only if the custom view cannot render on this firmware.
  function ListFallback() {
    useModel();
    var FC = findFunctionControl();
    if (!FC) return RN ? h(RN.View, { focusable: true, accessibilityLabel: "Dcord", style: { padding: 40 } }, T("Dcord could not load")) : null;
    var entry = function (id, label) {
      return { id: id, label: label, leftImageUri: { uri: ASSETS + "dcord.png" }, onPress: function () { select(id); } };
    };
    return h(FC, { title: "Dcord", listItems: state.connected
      ? [entry("mic", tr(micOff() ? "Unmute Mic" : "Mute Mic")), entry("ears", tr(state.deaf ? "Undeafen" : "Deafen")), entry("exit", tr("Leave Voice Chat"))]
      : [entry("rooms", tr("Open Dcord to join a call"))] });
  }

  function markBroken(why) {
    if (ui.broken) return;
    ui.broken = true;
    log("custom view failed, using list: " + why);
    setTimeout(emit, 0);
  }

  function Guard(props) {
    React.Component.call(this, props);
    this.state = { failed: false };
  }
  Guard.prototype = Object.create(React.Component.prototype);
  Guard.prototype.constructor = Guard;
  Guard.getDerivedStateFromError = function () { return { failed: true }; };
  Guard.prototype.componentDidCatch = function (err) { markBroken(err); };
  Guard.prototype.render = function () {
    return this.state.failed ? h(ListFallback, {}) : this.props.children;
  };

  function getMenu() {
    if (!rn()) markBroken("react-native not found");
    log("getMenu view=" + nav.view + " broken=" + ui.broken);
    return ui.broken ? h(ListFallback, {}) : h(Guard, {}, h(DcordMenu, {}));
  }

  // Sony's ControlButton badges have no mic, headset or red style, so the icon itself changes.
  function dockState() { return !state.connected ? "" : state.deaf ? "deaf" : state.muted ? "muted" : "mic"; }

  // Discord's status badge. Streaming wins while live, as on Discord; Invisible looks offline.
  var STATUS = ["online", "idle", "dnd", "offline"];
  // The link to the core: the worker answers "pull" by calling __dcordFeed with the state line,
  // before console.log returns. The core changes that line every second, so an unchanged one
  // means it is not running. up stays null while nothing has ever answered (demo).
  var core = { up: null, line: null, at: 0, asked: 0, heard: false };
  function settle() {
    var now = Date.now(), up = core.at > 0 && now >= core.at && now - core.at < 10000;
    if (up === core.up) return;
    core.up = up;
    log("core " + (up ? "running" : "not running"));
    if (!up) {
      era++; // an answer still on its way is history
      key = "";
      learned = false; // the next core may have other settings
      join.room = null;
      state.connected = state.joining = state.muted = state.deaf = state.loaded = state.ready = state.live = false;
      state.rooms = [];
      state.people = [];
      state.chats = null;
      state.channels = [];
      state.channelsOf = "";
      state.waiting = 0;
      chat = null;
      if (nav.view !== "home") goHome();
      state.error = "";
    }
    emit();
  }
  g.__dcordFeed = function (line) {
    core.heard = true;
    if (line.indexOf("3|") !== 0) return; // a missed read is not a quit: the 10 s limit covers it
    if (line.charAt(2) === "x") { core.at = 0; core.line = line; return settle(); } // the core quit
    // "3|c7|od|...": the second letter of the third field is your Discord status.
    var fields = line.split("|");
    if (fields.length < 4) return; // cut short: as a missed read
    var status = "oidn".indexOf(fields[2].charAt(1) || "-");
    var now = [status < 0 || fresh("status") ? state.status : status, state.connected, state.muted, state.deaf, state.live, state.joining];
    // The open menu has fuller answers of its own. A core that stopped leaves its last line behind:
    // its call counts again only once the line changes.
    if (!ui.open && (core.up !== false || (core.line !== null && line !== core.line))) {
      now[1] = /[cj]/.test(fields[1].charAt(0));
      now[2] = fields[2].charAt(0) === "m";
      now[3] = fields[2].charAt(0) === "d";
      now[4] = now[1] && !!fields[4];
      now[5] = fields[1].charAt(0) === "j";
    }
    if (now.join() !== [state.status, state.connected, state.muted, state.deaf, state.live, state.joining].join()) {
      state.status = now[0]; state.connected = now[1]; state.muted = now[2]; state.deaf = now[3]; state.live = now[4]; state.joining = now[5];
      emit();
    }
    var first = core.line === null;
    if (!first && line !== core.line) core.at = Date.now();
    core.line = line;
    if (!first) settle(); // running or long dead? the next line tells
  };
  function pull() {
    var now = Date.now(), resumed = now - core.asked > 5000 || now < core.asked;
    var known = core.heard && !resumed;
    core.asked = now;
    if (resumed) { core.line = null; core.at = 0; } // hidden for a while: start over, keep the badge
    var had = core.line !== null; // a first line needs a second one before it can tell
    try { console.log("[dcord] pull"); } catch (e) {}
    if (known && (had || core.line === null)) settle(); // also when nothing answers any more
  }

  function badge() { return core.up === false ? "offline" : state.connected && state.live ? "live" : STATUS[state.status]; }
  function statusMark(size, style) { return P("status-" + badge(), size, style); }

  // Sony tints the icon dark while selected. The status badge is its own view on top, like
  // Sony's badges, so it keeps its colour. It lies over the corner of the speech bubble, counted from
  // the middle of the button, where Sony also centres the 48x48 icon. Not with 50%: the view around
  // the 56 wide button is squeezed to 48. The dark disc fills the holes of Do Not Disturb and Offline,
  // which would vanish on white.
  function dockIcon(props) {
    var middle = ((props.style || {}).width || 56) / 2;
    return h(React.Fragment, {}, h(RN.Button, props),
      h(RN.View, { renderFrontOfFocus: true, testID: "dcord-status", style: { position: "absolute", left: middle + 5, top: middle - 19, width: 17, height: 17 } },
        /dnd|offline/.test(badge()) ? h(RN.View, { style: { position: "absolute", left: 1.5, top: 1.5, width: 14, height: 14, borderRadius: 7, backgroundColor: "#0b0e10" } }) : null,
        statusMark(17)));
  }

  function DcordControl() {
    var tick = React.useState(0);
    useModel();
    var ready = !!ControlButton;
    React.useEffect(function () {
      pull();
      var t = setInterval(pull, 2000);
      return function () { clearInterval(t); };
    }, []);
    React.useEffect(function () {
      if (ControlButton) {
        // A sibling dock button was sniffed between our render and this effect.
        if (!ready) tick[1](function (n) { return n + 1; });
        return;
      }
      var cb = function () { tick[1](function (n) { return n + 1; }); };
      waitingButtons.push(cb);
      return function () {
        var idx = waitingButtons.indexOf(cb);
        if (idx >= 0) waitingButtons.splice(idx, 1);
      };
    }, []);

    if (!ControlButton || (!rn() && !findFunctionControl())) return null;

    return h(ControlButton, mix({
      label: "Dcord",
      icon: { uri: ASSETS + "dock" + (dockState() && "-" + dockState()) + ".png" },
      getIcon: RN && RN.Button ? dockIcon : undefined,
      additionalAccessibilityLabel: [core.up === false ? tr("Offline") : state.connected && state.live ? tr("Streaming") : valueText("status")].concat(state.connected ? tr(state.deaf ? "Deafened" : state.muted ? "Muted" : state.joining ? "Connecting" : "Connected") : []).join(", "),
      visible: true,
      getMenu: getMenu
    }, menuSize()));
  }

  var dcordEntry = {
    id: CONTROL_ID,
    Component: DcordControl,
    telemetryName: CONTROL_ID,
    telemetryInteractCta: CONTROL_ID,
    locationScene: "function control:" + CONTROL_ID
  };

  var listCache = typeof WeakMap === "function" ? new WeakMap() : null;

  function withDcordControl(list) {
    if (!Array.isArray(list) || !list.length) return list;
    if (listCache && listCache.has(list)) return listCache.get(list);
    for (var i = 0; i < list.length; i++) {
      if (list[i] && list[i].id === CONTROL_ID) return list;
    }
    var looksLikeControls = false;
    for (var j = 0; j < list.length; j++) {
      var comp = list[j] && list[j].Component;
      if (list[j] && typeof list[j].id === "string" &&
          (typeof comp === "function" || (comp && typeof comp === "object"))) {
        looksLikeControls = true;
        break;
      }
    }
    if (!looksLikeControls) return list;

    var insertAt = 0;
    for (var k = 0; k < list.length; k++) {
      if (list[k] && list[k].id === "nexhen") {
        insertAt = k + 1;
        break;
      }
    }
    var next = list.slice();
    next.splice(insertAt, 0, dcordEntry);
    if (listCache) listCache.set(list, next);
    return next;
  }

  var customizing = false;
  var wasCustomizing = false;

  // Read-only: logs the dock list Control Center has saved, to show Dcord is not in it.
  function logSavedDock(when, userId) {
    try {
      var native = findExports(function (m) {
        return m.User && typeof m.User.getInfo === "function" && typeof m.User.setInfo === "function";
      });
      native.User.getInfo({ userId: userId, keys: ["controlCenterFunctionControlSettings"] }).then(function (res) {
        var v = (res.results[0] && res.results[0].value) || {};
        log("saved dock " + when + ": " + Object.keys(v).map(function (k) { return v[k]; }).join(","));
      }).then(null, function (e) { log("saved dock " + when + ": " + e); });
    } catch (e) { log("saved dock " + when + ": " + e); }
  }
  var stateIn = null;
  var stateOut = null;
  var sliceIn = null;
  var sliceOut = null;
  var loggedStateInject = false;
  var storeWrapped = false;

  function patchState(state) {
    if (!state || typeof state !== "object") return state;
    if (state === stateIn) return stateOut;
    var out = state;
    var keys = ownKeys(state);
    for (var i = 0; i < keys.length; i++) {
      var slice = state[keys[i]];
      if (!slice || typeof slice !== "object" || !Array.isArray(slice.controls)) continue;
      // Customize saves the visible list to the registry. Stay out of it.
      customizing = !!slice.isCustomFCScreen;
      if (customizing) break;
      var list = withDcordControl(slice.controls);
      if (list === slice.controls) continue;
      if (slice !== sliceIn) {
        sliceIn = slice;
        sliceOut = shallowCopy(slice);
        sliceOut.controls = list;
      }
      out = shallowCopy(state);
      out[keys[i]] = sliceOut;
      if (!loggedStateInject) {
        loggedStateInject = true;
        log("injected into state." + keys[i] + ".controls (len=" + list.length + ")");
      }
      break;
    }
    stateIn = state;
    stateOut = out;
    return out;
  }

  function wrapStore(st) {
    if (!st || typeof st !== "object" || st.__dcordStore ||
        typeof st.getState !== "function" ||
        typeof st.dispatch !== "function" ||
        typeof st.subscribe !== "function") return false;
    var origGetState = st.getState;
    st.getState = function () {
      return patchState(origGetState.call(st));
    };
    st.__dcordStore = true;
    storeWrapped = true;
    log("Redux store wrapped");
    return true;
  }

  function scanForStore() {
    if (storeWrapped) return;
    findExports(function (ex) {
      if (wrapStore(ex)) return true;
      if (ex && typeof ex === "object") {
        if (wrapStore(ex.default)) return true;
        if (wrapStore(ex.store)) return true;
      }
      return false;
    });
  }

  var loggedBarProps = false;
  var dcordSelected = false;
  var wrappedSelect = null;
  var origSelect = null;
  var wrappedDeselect = null;
  var origDeselect = null;

  function isDcordArg(arg) {
    return arg === CONTROL_ID || (arg && typeof arg === "object" && arg.id === CONTROL_ID);
  }

  function interceptElement(type, props) {
    if (!props || typeof props !== "object") return props;
    if (typeof props.isCustomFCScreen === "boolean") {
      customizing = props.isCustomFCScreen;
      if (props.userId && customizing !== wasCustomizing) {
        wasCustomizing = customizing;
        if (customizing) logSavedDock("before Customize", props.userId);
        else setTimeout(function () { logSavedDock("after Customize", props.userId); }, 1500);
      }
    }
    if (customizing) return withoutDcord(props);

    // Wrap Redux store on Provider (or any component receiving props.store).
    if (!storeWrapped && props.store) {
      wrapStore(props.store);
    }

    var isComponent = typeof type === "function" || (type && typeof type === "object");

    // Sniff stock ControlButton from any dock item (PSVR, Sound, Mic, nexHEN, etc.).
    if (!ControlButton && isComponent &&
        typeof props.getMenu === "function" && props.icon && props.label) {
      ControlButton = type;
      log("captured ControlButton (" + typeof type + ") from label=" + String(props.label));
      notifyButtonReady();
    }

    // Sniff FunctionControl (may be function, memo, or forwardRef object).
    if (!FunctionControlComp && isComponent &&
        typeof props.title === "string" && Array.isArray(props.listItems)) {
      FunctionControlComp = type;
      log("captured FunctionControl (" + typeof type + ") from title=" + props.title);
    }

    var next = null;
    var isBar = Array.isArray(props.unfilteredFunctionControls) || Array.isArray(props.functionControls);

    if (isBar) {
      if (!loggedBarProps) {
        loggedBarProps = true;
        log("Bar props keys: " + ownKeys(props).join(","));
      }
      if (!storeWrapped) scanForStore();
      if (Array.isArray(props.unfilteredFunctionControls)) {
        var patchedU = withDcordControl(props.unfilteredFunctionControls);
        if (patchedU !== props.unfilteredFunctionControls) {
          next = next || shallowCopy(props);
          next.unfilteredFunctionControls = patchedU;
        }
      }
      if (Array.isArray(props.functionControls)) {
        var patchedF = withDcordControl(props.functionControls);
        if (patchedF !== props.functionControls) {
          next = next || shallowCopy(props);
          next.functionControls = patchedF;
        }
      }
      if (typeof props.selectFunctionControl === "function" && props.selectFunctionControl !== wrappedSelect) {
        if (props.selectFunctionControl !== origSelect) {
          origSelect = props.selectFunctionControl;
          wrappedSelect = function (arg) {
            dcordSelected = isDcordArg(arg);
            log("selectFunctionControl(" + (arg && typeof arg === "object" ? arg.id : String(arg)) + ") dcordSelected=" + dcordSelected);
            return origSelect.apply(this, arguments);
          };
        }
        next = next || shallowCopy(props);
        next.selectFunctionControl = wrappedSelect;
      }
      if (typeof props.deselectFunctionControl === "function" && props.deselectFunctionControl !== wrappedDeselect) {
        if (props.deselectFunctionControl !== origDeselect) {
          origDeselect = props.deselectFunctionControl;
          wrappedDeselect = function () {
            if (dcordSelected) log("deselectFunctionControl()");
            dcordSelected = false;
            return origDeselect.apply(this, arguments);
          };
        }
        next = next || shallowCopy(props);
        next.deselectFunctionControl = wrappedDeselect;
      }
      // Only needed when the store could not be patched; otherwise a stale flag
      // would reopen the popup after Control Center resets its selection.
      if (!loggedStateInject && dcordSelected && !props.selectedFunctionControl) {
        next = next || shallowCopy(props);
        next.selectedFunctionControl = dcordEntry;
        log("supplied selectedFunctionControl=dcord");
      }
    }

    if (Array.isArray(props.controls)) {
      var patchedC = withDcordControl(props.controls);
      if (patchedC !== props.controls) {
        next = next || shallowCopy(props);
        next.controls = patchedC;
      }
    }
    return next || props;
  }

  // While Customize is open, strip Dcord from everything the bar can save.
  function withoutDcord(props) {
    var next = null;
    var keys = ["unfilteredFunctionControls", "functionControls", "visibleControls", "customControls", "controls"];
    var keep = function (c) { return c !== CONTROL_ID && !(c && c.id === CONTROL_ID); };
    for (var i = 0; i < keys.length; i++) {
      var list = props[keys[i]];
      if (!Array.isArray(list) || list.every(keep)) continue;
      next = next || shallowCopy(props);
      next[keys[i]] = list.filter(keep);
    }
    return next || props;
  }

  function wrapJsx(original) {
    var wrapped = function (type, props) {
      var nextProps = props;
      try {
        nextProps = interceptElement(type, props);
      } catch (e) {}
      if (nextProps === props) return original.apply(this, arguments);
      var args = Array.prototype.slice.call(arguments);
      args[1] = nextProps;
      return original.apply(this, args);
    };
    wrapped.__dcordWrapped = true;
    return wrapped;
  }

  var wrappedCount = 0;
  var jsxCaches = [];
  if (g.base_dll && g.base_dll.c) jsxCaches.push(g.base_dll.c);
  if (g.__dcordRequire && g.__dcordRequire.c) jsxCaches.push(g.__dcordRequire.c);
  for (var c = 0; c < jsxCaches.length; c++) {
    var cache = jsxCaches[c];
    var ids = ownKeys(cache);
    for (var i = 0; i < ids.length; i++) {
      try {
        var ex = cache[ids[i]] && cache[ids[i]].exports;
        if (!ex || typeof ex.jsx !== "function" || typeof ex.jsxs !== "function") continue;
        if (!ex.jsx.__dcordWrapped) {
          ex.jsx = wrapJsx(ex.jsx);
          if (ex.jsx.__dcordWrapped) wrappedCount++;
        }
        if (!ex.jsxs.__dcordWrapped) {
          ex.jsxs = wrapJsx(ex.jsxs);
          if (ex.jsxs.__dcordWrapped) wrappedCount++;
        }
      } catch (e) {}
    }
  }
  try {
    if (typeof React.createElement === "function" && !React.createElement.__dcordWrapped) {
      React.createElement = wrapJsx(React.createElement);
      if (React.createElement.__dcordWrapped) wrappedCount++;
    }
  } catch (e) {}

  // Pre-scan FunctionControl and Redux store once at startup.
  findFunctionControl();
  scanForStore();

  g.__dcordPanel = {
    DcordControl: DcordControl,
    DcordMenu: DcordMenu,
    state: state,
    nav: nav,
    ui: ui,
    OWN: OWN,
    pull: pull,
    sync: sync,
    wrapStore: wrapStore,
    getControlButton: function () { return ControlButton; },
    getFunctionControl: findFunctionControl
  };

  // The worker reports the menu as loaded when it sees this line.
  log((wrappedCount ? "panel active" : "ERROR: nothing to hook") + " (wrapped=" + wrappedCount + " req=" + (g.__dcordRequire ? "yes" : "no") + " cap=" + (g.__dcordCapture || "none") + " FC=" + (FunctionControlComp ? "ready" : "lazy") + ")");
})(typeof globalThis !== "undefined" ? globalThis : this);
