// Host unit test for scripts/capture.js and scripts/panel.js
// Simulates PS5 Control Center (NPXS40003) with nexHEN + native FunctionControl.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const captureSrc = fs.readFileSync(path.join(here, "../scripts/capture.js"), "utf8");
const panelSrc = fs.readFileSync(path.join(here, "../scripts/panel.js"), "utf8");
assert.equal(Buffer.byteLength(captureSrc, "utf8"), captureSrc.length, "capture.js must be pure ASCII");
assert.equal(Buffer.byteLength(panelSrc, "utf8"), panelSrc.length, "panel.js must be pure ASCII");

// The three programs agree on their folder: ShellUI sees /data as /user/data.
{
  const read = (file) => fs.readFileSync(path.join(here, "../..", file), "utf8");
  const dir = read("src/overlay.c").match(/#define MENU_DIR "([^"]+)"/)[1], protocol = read("control-center/src/protocol.hpp");
  assert.ok(protocol.includes(`kParentDir = "${dir}"`) && protocol.includes(`kWorkerDir = "/user${dir}"`), "loader and worker folders");
  assert.ok(panelSrc.includes(`ASSETS = "/user${dir}/"`), "the menu's pictures");
  for (const file of ["worker.lock", "off"]) assert.ok(read("src/overlay.c").includes(`MENU_DIR "/${file}"`) && read("control-center/src/worker.cpp").includes(`kWorkerDir, "${file}"`), file);
  assert.ok(read("src/overlay.c").includes('MENU_DIR "/loads.bin"') && read("control-center/src/parent.cpp").includes('kParentDir, "loads.bin"'), "loads.bin");
}

function makeFakeReact() {
  let activeHookStates = [];
  let hookIndex = 0;
  function createElement(type, props, ...children) {
    return { type, props: { ...(props || {}), children } };
  }
  function useState(init) {
    const states = activeHookStates;
    const idx = hookIndex++;
    if (states.length <= idx) states.push(typeof init === "function" ? init() : init);
    const set = (v) => { states[idx] = typeof v === "function" ? v(states[idx]) : v; };
    return [states[idx], set];
  }
  function useEffect() {}
  const useRef = (current) => useState({ current })[0];
  function Component(props) { this.props = props; }
  // Expands components (state kept per component type) into host elements.
  function renderTree(el, stateStore) {
    if (Array.isArray(el)) return el.map((e) => renderTree(e, stateStore));
    if (!el || typeof el !== "object") return el;
    if (el.type.prototype?.render) return renderTree(new el.type(el.props).render(), stateStore);
    if (typeof el.type === "function") {
      const prev = [activeHookStates, hookIndex];
      if (!stateStore.has(el.type)) stateStore.set(el.type, []);
      activeHookStates = stateStore.get(el.type);
      hookIndex = 0;
      const out = el.type(el.props || {});
      [activeHookStates, hookIndex] = prev;
      return renderTree(out, stateStore);
    }
    return { ...el, props: { ...el.props, children: renderTree(el.props.children, stateStore) } };
  }
  return { React: { createElement, useState, useEffect, useRef, Component }, renderTree };
}

const { React, renderTree } = makeFakeReact();
const jsxRuntime = {
  jsx: (type, props) => React.createElement(type, props),
  jsxs: (type, props) => React.createElement(type, props)
};
function FakeFunctionControl(props) { return { type: "FunctionControl", props }; }

let now = null;
class FakeDate extends Date { static now() { return now ?? Date.now(); } }
// Timers run only when the test says so; the fake core answers at once.
const timers = [];
const runTimers = (ms) => { for (const t of timers) if (t.f && t.ms === ms) { const f = t.f; t.f = null; f(); } };
const KEY = "ab".repeat(32);
const person = (id, name, more) => ({ id, name, self: false, avatar: "", mute: false, deaf: false, volume: 100, silenced: false, ...more });
// 101-109 are in one server; 201 is a group call, 301 in a server of your own.
const room = (n, count) => ({ owned: false, guild: "10", channel: String(100 + n), server: "Big Server", name: "Room " + n, names: count ? "Bob" : "", count, faces: count ? [{ name: "Bob", avatar: "2_b0b" }] : [] });
const icons = { 10: "10_beef", 20: "", 30: "30_cafe", 201: "201_c4e4" };
// The core's own list (SETTINGS_JSON=1 build/host/web-test prints it), and settings this panel
// has never heard of: one more in a group, a group too long for one screen, and a new kind.
const settings = JSON.parse(fs.readFileSync(new URL("settings.json", import.meta.url), "utf8"));
const madeUp = (key, type, labels) => ({ key, title: "New " + key, help: "Help for " + key, type, min: 0, labels });
settings.find((g) => g.title === "Alerts").rows.push(madeUp("made_up", "toggle", ["Off", "On"]), madeUp("mic", "toggle", ["Off", "On"]), madeUp("later", "colour wheel", []));
settings.push({ title: "Extras", rows: [1, 2, 3, 4, 5, 6, 7, 8, 9].map((n) => madeUp("extra" + n, "choice", ["A", "B", "C"])) });
const fake = { posts: [], refuse: null, headers: null, down: false, held: null, slow: false, gets: 0, lists: 0, menu: {
  ready: true, rooms_total: 9, rooms_live: 3, prefs: { mic_gain: 4, call_volume: 5, headset_volume: 10, golive_quality: 0, golive_bitrate: 0 },
  call: { state: "connected", channel: "101", guild: "10", name: "Room 1", server: "Server 1", icon: "10_beef", mute: false, system_mute: false, deaf: false, since_ms: 1000, live: "off", viewers: 0, speaking: ["2"],
    people: [person("1", "Me", { self: true }), person("2", "Bob"), person("3", "Cy"), person("4", "Dee", { mute: true }), person("5", "\u00c9lo"), person("6", "Fay")] },
  rooms: [1, 2, 3, 4, 5, 6, 7, 8, 9].map((n) => room(n, n <= 3 ? 6 - n : 0)).concat([
    { ...room(1, 2), guild: "", channel: "201", name: "Crew", server: "Group call" },
    { ...room(2, 0), guild: "30", channel: "301", name: "Lounge", server: "Zed Base", owned: true },
    { ...room(2, 0), guild: "20", channel: "401", name: "Quiet", server: "Alpha", owned: false }]) } };
// Messages: three recent chats, 9 friends, a server with 14 channels in 6 categories; one chat of 70 messages.
const recent = (id, name, more) => ({ id, name, icon: "", guild: "", server: "", user: "", can_send: true, unread: false, mentions: 0, ...more });
const lines = (from, to) => Array.from({ length: to - from + 1 }, (_, i) => ({ id: String(from + i), name: i % 2 ? "Bob" : "Me", icon: "2_b0b", text: "Line " + (from + i), at: 1000, self: i % 2 === 0, mention: false }));
const talk = { status: 200, chats: {
  recent: [recent("20", "Bob", { user: "2", unread: true, mentions: 2, icon: "2_b0b" }), recent("11", "news", { guild: "10", server: "Big Server", can_send: false, unread: true, mentions: 1 }), recent("21", "Crew", { server: "Group" })],
  friends: ["Al", "Bob", "Cy", "Dee", "Eve", "Fay", "Gus", "Hal", "Ida"].map((name, i) => ({ id: String(i + 1), name, icon: "", chat: name === "Bob" ? "20" : "", status: ["online", "idle", "dnd"][i] || "offline", game: i ? "" : "Chess" })),
  servers: [{ id: "10", name: "Big Server", icon: "10_beef", channels: 14, unread: true, mentions: 1 }] },
  channels: Array.from({ length: 14 }, (_, i) => recent(String(600 + i), "room-" + i, { guild: "10", server: "Big Server", category: i < 2 ? "" : "Group " + (i >> 1) })),
  all: { 20: lines(131, 200) }, sent: [], reads: 0, unread: true, edits: 0 };
const page = (q) => {
  const all = talk.all[q.get("channel")] || [], end = q.get("before") ? all.findIndex((m) => m.id === q.get("before")) : all.length;
  const part = all.slice(Math.max(0, end - 30), end); talk.reads++;
  return talk.status === 200 ? { status: 200, messages: part.filter((m) => !m.hidden), more: end > 30, oldest: part[0]?.id || "", last: part.at(-1)?.id || "", edits: talk.edits, newest: talk.newest || all.at(-1)?.id || "", unread: talk.unread } : { status: talk.status, messages: [], newest: "", oldest: "", more: false, unread: false };
};
// Microphones and outputs as src/overlay.c writes them; two headsets of one kind in the outputs.
const gear = { overlay: "running", in: ["0.0.0~Automatic (Bob%E2%80%99s Buds)", "1.0.0~TV / Controller", "3.0.0~Bob%E2%80%99s Buds"],
  out: ["0.0.0~Automatic (TV / Controller)", "1.0.0~TV / Controller", "4.10.20~Desk DAC", "4.10.21~Desk DAC", "4.30.40~USB audio", "4.1.2~Odd %FF%7C%2C"] };
const wire = (p) => "0.0.0.0" + ["in", "out"].map((d) => {
  const choice = p[d === "in" ? "microphone" : "speaker"] || 0, id = choice === 4 ? `4.${p["usb_" + d + "_vid"]}.${p["usb_" + d + "_pid"]}~` : choice + ".0.0~";
  return `;${d}:${Math.max(0, gear[d].findIndex((x) => x.startsWith(id)))}:${gear[d]}`;
}).join("");
class FakeXhr {
  headers = {}; readyState = 0;
  open(method, url) { this.method = method; this.url = url; }
  setRequestHeader(k, v) { this.headers[k] = v; }
  abort() {}
  send(body) {
    if (fake.down) return this.onerror();
    fake.headers = this.headers;
    if (this.method === "GET" && !ui.open) fake.gets++;
    const file = this.url.replace("http://127.0.0.1:9041", ""), m = fake.menu;
    this.readyState = 4; this.status = 200; this.responseText = "{}";
    if (file.startsWith("/api/menu?")) fake.last = file;
    if (this.headers["X-Core-Key"] !== KEY) this.status = 403;
    else if (file.startsWith("/api/menu/messages")) this.responseText = JSON.stringify(page(new URL(this.url).searchParams));
    else if (file === "/api/send") { talk.sent.push(JSON.parse(body)); this.responseText = JSON.stringify({ status: talk.status, body: {} }); }
    else if (file === "/api/menu/text") {
      assert.ok(body.length < 15000); const ask = JSON.parse(body).texts; talk.from = JSON.parse(body).me; talk.asked = [...(talk.asked || []), ...ask];
      this.responseText = JSON.stringify({ texts: ask.map((t) => t.text.includes("broken") ? null : Array.from({ length: Math.min(t.lines, Math.ceil(t.text.length / 100)) }, (_, i) => ({ file: "p" + t.text.length + "-" + i, width: 90 }))) });
    }
    else if (file === "/api/dm") this.responseText = JSON.stringify({ status: talk.status, body: { id: "77" } });
    else if (file === "/api/ack" && talk.lost) { talk.lost++; this.responseText = JSON.stringify({ status: talk.refused || 500 }); }
    else if (file === "/api/ack") { talk.acked = JSON.parse(body); talk.unread = false; this.responseText = JSON.stringify({ status: 200 }); }
    else if (this.method === "GET") this.responseText = JSON.stringify({ ...m, rooms: file.includes("rooms=1") ? m.rooms : undefined, icons: file.includes("rooms=1") ? icons : undefined, settings: file.includes("settings=1") && ++fake.lists && !fake.bare ? settings : undefined, waiting: 2,
      chats: file.includes("chats=1") ? talk.chats : undefined, audio: file.includes("audio=1") ? { list: gear.cut || wire(m.prefs), overlay: gear.overlay } : undefined, ...(file.includes("&guild=") ? { guild: file.match(/guild=(\d+)/)[1], channels: talk.channels } : {}),
      ...(file.includes("&chat=") ? { chat: file.match(/chat=(\d+)/)[1], newest: talk.newest || talk.all[file.match(/chat=(\d+)/)[1]]?.at(-1)?.id || "", edits: talk.edits } : {}) });
    else if (fake.refuse) { this.status = 409; this.responseText = fake.refuse; }
    else {
      const b = JSON.parse(body); this.status = 202; fake.posts.push([file, b]);
      if (file === "/api/voice/set") Object.assign(m.call, b);
      if (file === "/api/voice/leave") Object.assign(m.call, { state: "idle", channel: "", people: [], live: "off", mute: false, deaf: false });
      if (file === "/api/voice/broadcast") m.call.live = b.on ? "live" : "off";
      if (file === "/api/prefs") Object.assign(m.prefs, b);
      if (file === "/api/voice/person") Object.assign(m.call.people.find((p) => p.id === b.user), "muted" in b ? { silenced: b.muted } : { volume: b.volume });
      if (file === "/api/menu/join" && !fake.slow) { const r = m.rooms.find((x) => x.channel === b.channel); Object.assign(m.call, { state: "connecting", channel: r.channel, name: r.name, server: r.server, live: "off", people: [person("1", "Me", { self: true })] }); }
    }
    const fire = () => this.onreadystatechange();
    fake.held ? fake.held.push(fire) : fire();
  }
}
const sandbox = {
  console: { log: () => {} },
  Date: FakeDate, Math, Object, Array, String, Number, setTimeout: (f, ms) => timers.push({ f, ms }), clearTimeout(id) { if (id) timers[id - 1].f = null; }, XMLHttpRequest: FakeXhr, JSON, setInterval: () => 0, clearInterval() {},
  HermesInternal: {},
  base_dll: {
    c: {
      1: { exports: React },
      2: { exports: jsxRuntime }
    }
  },
  WeakMap
};
sandbox.globalThis = sandbox;
vm.createContext(sandbox);

// 1. Capture webpack require containing Sony's FunctionControl export.
vm.runInContext(captureSrc, sandbox);
const fakeReq = Object.assign(() => ({}), {
  c: { 1: { exports: { View: "View", Text: "Text", Image: "Image", TextInput: "TextInput", Button: "Button", PopupMenuPS: "PopupMenuPS", MenuListItemPS: { Selectable: "Selectable" }, findNodeHandle: () => 1, FocusLayerPS: "FocusLayerPS", StyleSheet: {}, FontSizePS: { SizeXSmall: 24, SizeNormal: 30 } } }, 42: { l: true, exports: { FunctionControl: FakeFunctionControl } } },
  m: { 42: () => {} }
});
vm.runInContext(`(function(req){ var m = { exports: {} }; (function(a,b,c){}).call(m.exports, m, m.exports, req); })`, sandbox)(fakeReq);
assert.equal(sandbox.__dcordRequire, fakeReq);

// 2. Early run without React must not permanently disable install.
const earlySandbox = { console: { log: () => {} }, Object, Array, String, Date, Math };
earlySandbox.globalThis = earlySandbox;
vm.createContext(earlySandbox);
vm.runInContext(panelSrc, earlySandbox);
assert.equal(earlySandbox.__dcordPanelInstalled, undefined);

// 3. Install panel.js in simulated Control Center.
vm.runInContext(panelSrc, sandbox);
assert.ok(sandbox.__dcordPanelInstalled);
assert.equal(sandbox.__dcordPanel.getFunctionControl(), FakeFunctionControl);

function StockControlButton(props) { return jsxRuntime.jsx("StockControlButton", props); }
function FunctionControlBar(props) { return jsxRuntime.jsx("Bar", props); }
function NexHenControl() {
  return jsxRuntime.jsx(StockControlButton, {
    label: "nexHEN",
    icon: { uri: "/system_ex/vsh_asset/nexHENic.png" },
    visible: true,
    getMenu: () => jsxRuntime.jsx(FakeFunctionControl, { title: "nexHEN", listItems: [] })
  });
}
function SoundControl() {
  return jsxRuntime.jsx(StockControlButton, {
    label: "Sound",
    icon: { uri: "sound" },
    visible: true,
    getMenu: () => jsxRuntime.jsx(FakeFunctionControl, { title: "Sound", listItems: [] })
  });
}

NexHenControl();

// Simulate Redux Provider + store.getState() where stock Components are React.memo objects (not functions!)
const fakeReduxState = {
  controlBar: {
    controls: [{ id: "sound", Component: { $$typeof: "react.memo", type: SoundControl } }],
    selectedFunctionControlId: "dcord"
  }
};
const fakeStore = {
  getState: () => fakeReduxState,
  dispatch: () => {},
  subscribe: () => () => {}
};
function Provider(props) { return jsxRuntime.jsx("Provider", props); }
jsxRuntime.jsx(Provider, { store: fakeStore });
const mappedControls = fakeStore.getState().controlBar.controls;
assert.deepEqual(mappedControls.map((c) => c.id), ["dcord", "sound"], "store.getState() must inject dcord even when stock Components are React.memo objects");
const foundSelected = mappedControls.find((c) => c.id === fakeStore.getState().controlBar.selectedFunctionControlId);
assert.equal(foundSelected?.id, "dcord", "mapper controls.find() must find dcord");

const barEl = jsxRuntime.jsx(FunctionControlBar, {
  unfilteredFunctionControls: [
    { id: "nexhen", Component: NexHenControl },
    { id: "sound", Component: SoundControl }
  ],
  functionControls: [
    { id: "nexhen", Component: NexHenControl },
    { id: "sound", Component: SoundControl }
  ],
  selectedFunctionControl: undefined,
  selectFunctionControl: () => {},
  deselectFunctionControl: () => {}
});
assert.deepEqual(barEl.props.unfilteredFunctionControls.map((c) => c.id), ["nexhen", "dcord", "sound"]);
assert.deepEqual(barEl.props.functionControls.map((c) => c.id), ["nexhen", "dcord", "sound"]);

// Simulate user pressing Cross on Dcord -> selectFunctionControl("dcord") -> next render gets selectedFunctionControl.
barEl.props.selectFunctionControl("dcord");
const barSelected = jsxRuntime.jsx(FunctionControlBar, {
  unfilteredFunctionControls: [{ id: "nexhen", Component: NexHenControl }],
  functionControls: [{ id: "nexhen", Component: NexHenControl }],
  selectedFunctionControl: undefined
});
assert.equal(barSelected.props.selectedFunctionControl, undefined, "patched store owns the selection; a stale flag must not reopen the popup");

const barNoNex = jsxRuntime.jsx(FunctionControlBar, {
  unfilteredFunctionControls: [{ id: "sound", Component: SoundControl }]
});
assert.deepEqual(barNoNex.props.unfilteredFunctionControls.map((c) => c.id), ["dcord", "sound"]);

// 4. Customize saves the visible list to the registry: Dcord must not be in it.
const customizing = jsxRuntime.jsx(FunctionControlBar, {
  isCustomFCScreen: true,
  unfilteredFunctionControls: [{ id: "dcord", Component: NexHenControl }, { id: "sound", Component: SoundControl }],
  functionControls: [{ id: "sound", Component: SoundControl }]
});
assert.deepEqual(customizing.props.unfilteredFunctionControls.map((c) => c.id), ["sound"]);
assert.deepEqual(customizing.props.functionControls.map((c) => c.id), ["sound"]);
const customState = { controlBar: { controls: [{ id: "sound", Component: SoundControl }], isCustomFCScreen: true } };
const customStore = { getState: () => customState, dispatch() {}, subscribe() {} };
sandbox.__dcordPanel.wrapStore(customStore);
assert.deepEqual(customStore.getState().controlBar.controls.map((c) => c.id), ["sound"]);

const customPanel = jsxRuntime.jsx("CustomPanel", { functionControls: [{ id: "sound", label: "Sound" }] });
assert.deepEqual(customPanel.props.functionControls.map((c) => c.id), ["sound"], "Customize panel items have no Component; never inject there");

// 5. Drive the real menu: every view renders, and each control does its job.
const { state, nav, ui } = sandbox.__dcordPanel;
const stateStore = new Map();
const btnEl = barEl.props.unfilteredFunctionControls[1].Component();
assert.equal(btnEl.props.label, "Dcord");
assert.ok(btnEl.props.icon.uri.endsWith("/dock.png"));

const dockButton = () => barEl.props.unfilteredFunctionControls[1].Component();
const icon = () => path.basename(dockButton().props.icon.uri);
const spoken = () => dockButton().props.additionalAccessibilityLabel;
const assets = new Set(fs.readdirSync(path.join(here, "../assets")));
function screen() {
  const found = { pictures: [], drawn: [], failing: [], loaded: [], text: [], tap: {}, back: null, square: null, picker: null };
  (function walk(el) {
    if (Array.isArray(el)) return el.forEach(walk);
    if (typeof el === "string") return void found.text.push(el);
    if (!el || typeof el !== "object") return;
    if (el.type === "Text") assert.ok([24, 30].includes(el.props.style.fontSize), `unsupported fontSize ${el.props.style.fontSize}`);
    if (el.type === "Image") assert.ok(el.props.source.uri.startsWith("/user/data/dcord/overlay/av/") ? found.pictures.push(path.basename(el.props.source.uri)) : el.props.source.uri.startsWith("/user/data/dcord/overlay/tx/") ? found.drawn.push([path.basename(el.props.source.uri), el.props.style.width, el.props.style.height]) : assets.has(path.basename(el.props.source.uri)), `missing asset ${el.props.source.uri}`);
    if (el.type === "Image" && el.props.onError) { found.failing.push(el.props.onError); found.loaded.push(el.props.onLoad); }
    if (el.type === "PopupMenuPS") return void (found.picker = el.props);
    if (el.props.ref) el.props.ref({ focus() {} });
    if (el.props.focusable) found.tap[el.props.testID.replace("dcord-", "")] = el.props;
    if (el.props.onBackKeyDown) { found.back = el.props.onBackKeyDown; found.square = el.props.onSquareKeyDown; }
    walk(el.props.children);
  })(renderTree(btnEl.props.getMenu(), stateStore));
  assert.equal(ui.broken, false);
  assert.ok(Object.keys(found.tap).length, `nothing focusable in ${nav.view}`);
  const { menuWidth, menuHeight } = barEl.props.unfilteredFunctionControls[1].Component().props;
  assert.ok(menuWidth >= 652 && menuWidth <= 1536 && menuHeight >= 216 && menuHeight <= 810, `${nav.view} exceeds Sony popup limits`);
  return found;
}
const press = (id) => { const s = screen(); assert.ok(s.tap[id], `${id} not in ${nav.view}`); s.tap[id].onFocus(); s.tap[id].onPress(); };
// Worst-case order: Sony asks to close before it reports the choice.
const choose = (i) => {
  const { onRequestClose, onItemSelect, onClose } = screen().picker;
  onRequestClose({}); assert.equal(screen().picker.open, false, "list stays mounted while closing");
  onItemSelect({ nativeEvent: { position: i } }); onClose({});
};
const pick = (id, i) => {
  press(id);
  const items = screen().picker.contextItems;
  assert.deepEqual(items.map((x) => x.props.checked), items.map((x, n) => n === (id === "status" ? state.status : state.prefs[id])), "current choice is checked");
  choose(i);
  assert.equal(screen().picker, null, "list closes after a choice");
};
const back = (e) => screen().back(e);

// The core's key comes through the console log; everything else over its API.
let answer;
sandbox.console.log = (m) => {
  if (m === "[dcord] key") sandbox.__dcordKey(KEY);
  if (m === "[dcord] pull" && answer !== undefined) sandbox.__dcordFeed(answer);
};
const { sync } = sandbox.__dcordPanel, lastPost = () => fake.posts.at(-1);
assert.equal(screen().text.includes("Connected"), false); assert.deepEqual(Object.keys(screen().tap), ["rooms", "chat", "settings"]);
ui.open = true; sync();
assert.equal(fake.headers["X-Discord-Native"], "1"); assert.equal(fake.headers["X-Dcord-Menu"], "1", "the menu is not the app");
assert.ok(["Connected", "Room 1", "Server 1", "+1", "3 live"].every((t) => screen().text.includes(t)));
press("mic"); assert.deepEqual(lastPost(), ["/api/voice/set", { mute: true, deaf: false }]); assert.ok(screen().text.includes("Unmute"));
press("ears"); assert.equal(state.deaf, true);
press("mic"); assert.deepEqual(lastPost(), ["/api/voice/set", { mute: false, deaf: false }]); assert.equal(state.deaf || state.muted, false, "unmuting while deafened clears both");

press("voice");
assert.equal(screen().tap["2"].onRightKeyDown({}), false, "slider must consume left/right");
assert.equal(state.people[0].volume, 105);
sync(); assert.equal(state.people[0].volume, 105, "an answer already on its way does not undo the slider");
for (let i = 0; i < 50; i++) screen().tap["2"].onLeftKeyDown({});
assert.equal(state.people[0].volume, 0, "volume clamps at 0");
const sent = fake.posts.length; runTimers(250);
assert.equal(fake.posts.length, sent + 1, "one save where the slider stops"); assert.deepEqual(lastPost(), ["/api/voice/person", { user: "2", volume: 0 }]);
press("3"); assert.deepEqual(lastPost(), ["/api/voice/person", { user: "3", muted: true }]); assert.equal(state.people[1].muted, true);
screen().tap["pref-mic_gain"].onRightKeyDown({}); assert.ok(screen().text.includes("Mic Volume")); assert.equal(state.prefs["pref-mic_gain"], 5); runTimers(250); assert.deepEqual(lastPost(), ["/api/prefs", { mic_gain: 5 }]);
// Three people fit; the list moves under the focus and back.
assert.ok(!screen().tap["5"]); screen().tap["4"].onFocus(); assert.equal(screen().tap["4"].onDownKeyDown({}), false);
assert.equal(nav.cursor, "5"); assert.ok(screen().tap["5"] && !screen().tap["2"]);
screen().tap["3"].onFocus(); screen().tap["3"].onUpKeyDown({}); assert.equal(nav.cursor, "2"); assert.ok(!screen().tap["2"].onUpKeyDown);

press("chat"); assert.equal(nav.view, "chats");
assert.equal(back({ keyEventType: "Repeat" }), false); assert.equal(nav.view, "chats", "held Circle must not skip views");
assert.equal(back({}), false); assert.equal(nav.view, "voice");
assert.equal(back({}), false); assert.equal(nav.view, "home");
assert.equal(back({}), true, "Circle on home falls through so Sony closes the popup");

press("live"); pick("pref-golive_quality", 1); assert.deepEqual(lastPost(), ["/api/prefs", { golive_quality: 1 }]); press("broadcast");
assert.deepEqual(lastPost(), ["/api/voice/broadcast", { on: true }]); assert.equal(state.live, true); assert.equal(nav.view, "home");
press("live"); assert.equal(state.live, false, "Stop ends the stream at once"); assert.equal(nav.view, "home");
fake.refuse = "Join a call first."; press("live"); press("broadcast"); assert.equal(state.live, false, "a refusal shows what is really set");
assert.ok(screen().text.includes("Join a call first.")); fake.refuse = null;

// Dock icon follows the call.
for (const [muted, deaf, isLive, want] of [[0, 0, 0, "dock-mic"], [1, 0, 0, "dock-muted"], [1, 1, 0, "dock-deaf"], [0, 1, 0, "dock-deaf"], [0, 0, 1, "dock-mic"], [1, 0, 1, "dock-muted"], [0, 1, 1, "dock-deaf"]]) {
  Object.assign(state, { muted: !!muted, deaf: !!deaf, live: !!isLive });
  for (const [i, name] of ["online", "idle", "dnd", "offline"].entries()) {
    state.status = i;
    const want = `status-${isLive ? "live" : name}.png`;
    assert.ok(JSON.stringify(dockButton().props.getIcon({})).includes(want), want);
    assert.ok(assets.has(want));
  }
  state.status = 0;
  assert.equal(icon(), want + ".png"); assert.ok(assets.has(icon()));
  assert.equal(spoken(), (isLive ? "Streaming, " : "Online, ") + (deaf ? "Deafened" : muted ? "Muted" : "Connected"));
}
// Outside a call it is the face, muted or not, and the status instead of live.
Object.assign(state, { connected: false, muted: true, deaf: true, live: true });
assert.equal(icon(), "dock.png"); assert.equal(spoken(), "Online"); assert.ok(JSON.stringify(dockButton().props.getIcon({})).includes("status-online.png"));
state.connected = true;
// All of the badge sits inside the white circle Sony draws when selected, whatever the button's size; the preview checks
// the place in Sony's layout.
for (const [style, size] of [[{ width: 56, height: 56 }, 56], [{ width: 64, height: 64 }, 64], [undefined, 56]]) {
  const box = dockButton().props.getIcon({ style }).props.children[1].props.style;
  const x = box.left + box.width / 2 - size / 2, y = box.top + box.height / 2 - size / 2;
  assert.deepEqual([x, y, box.width], [13.5, -10.5, box.height]); assert.ok(Math.hypot(x, y) + box.width / 2 < 27, "circle of radius 28");
}
Object.assign(state, { muted: false, deaf: false, live: true });

// Rooms: own room opens the call, another one asks first, joining leads back home.
fake.menu.call.live = "live"; sync();
{ // The PS5 may report the focus on Back after the list has arrived: the first row gets it back, once.
  const all = state.rooms; state.rooms = []; press("rooms"); const first = nav.cursor; assert.notEqual(first, "back"); screen().tap.back.onFocus(); sync(); assert.equal(nav.cursor, first);
  screen().tap[first].onFocus(); screen().tap.back.onFocus(); sync(); assert.equal(nav.cursor, "back", "they went there themselves"); back({}); }
press("rooms"); assert.equal(nav.view, "rooms");
assert.deepEqual(Object.keys(screen().tap), ["back", "room-101", "room-102", "room-103", "room-201", "server-30"], "live rooms, group calls, servers with your own first");
assert.ok(["Live now", "Group calls", "Servers", "Crew", "1 voice channel", "In call"].every((t) => screen().text.includes(t)));
assert.ok(["In call", "Big Server  \u00b7  Bob", "+3"].every((t) => screen().text.includes(t)), "a live room here names its server");
assert.equal(nav.cursor, "room-101", "starts at your call");
assert.deepEqual(screen().pictures, ["10_beef.png", "2_b0b.png", "10_beef.png", "2_b0b.png", "10_beef.png", "2_b0b.png", "201_c4e4.png", "2_b0b.png", "30_cafe.png"], "pictures of servers, groups and the people inside");
for (const want of ["room-201", "server-30", "room-101"]) { screen().square({}); assert.equal(nav.cursor, want, "Square: the next section, then the top again"); }
screen().square({}); screen().square({}); assert.equal(nav.cursor, "server-30");
assert.ok(screen().tap["server-10"] && screen().tap["server-20"] && !screen().tap["room-101"], "Square scrolls its section into view"); assert.ok(screen().text.includes("A"), "no icon: its initial"); assert.ok(screen().text.includes("9 voice channels"));
press("server-10"); assert.equal(nav.view, "server"); assert.equal(nav.cursor, "room-101"); assert.ok(["Big Server", "Live now", "Voice channels", "Bob"].every((t) => screen().text.includes(t)));
assert.ok(screen().tap["room-106"] && !screen().tap["room-107"] && !screen().tap["room-301"], "six rows fit, of this server only");
assert.equal(screen().pictures[0], "10_beef.png", "the server's icon heads its page");
screen().tap["room-106"].onFocus(); for (const n of [107, 108, 109]) { screen().tap["room-" + (n - 1)].onDownKeyDown({}); assert.equal(nav.cursor, "room-" + n); }
assert.ok(!screen().tap["room-109"].onDownKeyDown && !screen().tap["room-103"], "end of the list");
back({}); assert.equal(nav.view, "rooms"); assert.equal(nav.cursor, "server-10"); press("server-10");
nav.cursor = "room-101"; press("room-101"); assert.equal(nav.view, "voice"); back({});
press("room-102"); assert.equal(nav.view, "switch"); assert.equal(state.room, "101"); assert.ok(screen().text.includes("Room 2"));
press("cancel"); assert.equal(nav.view, "server");
fake.refuse = "Room ended"; press("room-103"); press("switch"); assert.equal(nav.view, "server"); assert.ok(screen().text.includes("Room ended")); fake.refuse = null;
press("room-104"); press("switch"); assert.deepEqual(lastPost(), ["/api/menu/join", { guild: "10", channel: "104" }]);
assert.equal(nav.view, "voice"); assert.equal(state.room, "104"); assert.equal(state.live, false); assert.ok(screen().text.includes("Nobody else is here yet") && screen().text.includes("Connecting"));
fake.menu.call.state = "connected"; back({}); assert.equal(nav.view, "home");

// Answers come late and out of order on a real console.
const release = () => { const list = fake.held; fake.held = []; list.forEach((f) => f()); };
const settleAll = () => { while (fake.held.length) release(); fake.held = null; };
fake.held = []; sync(); press("mic"); release(); assert.equal(state.muted, true, "an answer from before the press is dropped"); settleAll(); assert.equal(state.muted, true);
press("mic");
press("rooms"); nav.cursor = "server-10"; press("server-10"); press("room-101"); fake.held = []; sync(); press("switch"); fake.slow = false;
back({}); back({}); back({}); press("mic"); press("ears"); settleAll(); assert.equal(state.room, "101"); assert.equal(nav.view, "home", "a late join moves nobody who went elsewhere");
press("rooms"); nav.cursor = "server-10"; press("server-10"); assert.ok(!screen().text.includes("Joining\u2026"), "no join left hanging");
fake.slow = true; press("room-102"); press("switch"); assert.ok(nav.view === "switch" && state.room === "101", "still in the old call: not joined yet");
fake.menu.call.channel = "102"; fake.menu.call.name = "Room 2"; sync(); assert.equal(nav.view, "voice"); assert.equal(state.name, "Room 2"); back({});
press("rooms"); nav.cursor = "server-10"; press("server-10"); press("room-103"); press("switch"); now = Date.now() + 21000; sync(); now = null; assert.equal(nav.view, "server"); assert.ok(screen().text.includes("Could not join.")); fake.slow = false; back({}); back({}); assert.equal(nav.view, "home");
fake.down = true; press("ears"); assert.ok(screen().text.includes("Dcord did not answer. Try again.")); fake.down = false; sync(); assert.equal(state.deaf, fake.menu.call.deaf);
if (state.deaf || state.muted) press("mic");
// Somebody leaves while their row has the focus: the next row gets it.
fake.menu.call.people = [person("1", "Me", { self: true }), person("2", "Bob"), person("3", "Cy")]; sync(); press("voice"); screen().tap["2"].onFocus();
fake.menu.call.people.splice(1, 1); sync(); screen(); assert.equal(nav.cursor, "3");
// The call ends while you read messages: Circle does not lead back into it.
press("chat"); const keep = { ...fake.menu.call }; Object.assign(fake.menu.call, { state: "idle", channel: "", people: [] }); sync();
assert.equal(nav.view, "chats"); back({}); assert.equal(nav.view, "home");
Object.assign(fake.menu.call, keep, { people: [person("1", "Me", { self: true })] }); sync();

// Pressed just as the call ended elsewhere: the reason is still there on the page you land on.
press("voice"); fake.refuse = "Not in a call."; const call = { ...fake.menu.call }; Object.assign(fake.menu.call, { state: "idle", channel: "", people: [] }); press("mic");
assert.equal(nav.view, "home"); assert.ok(screen().text.includes("Not in a call.")); fake.refuse = null; Object.assign(fake.menu.call, call); sync();
// A call that breaks after it started connecting says why, once, on the page it leads back to.
press("voice"); Object.assign(fake.menu.call, { state: "error", error: "Voice server unreachable." }); sync();
assert.equal(nav.view, "home"); assert.ok(screen().text.includes("Voice server unreachable."));
press("chat"); back({}); sync(); assert.ok(!screen().text.includes("Voice server unreachable."), "gone after moving on");
Object.assign(fake.menu.call, call, { error: "" }); sync();
// The same while switching: back from the question, with the reason.
fake.slow = true; press("rooms"); press("room-103"); press("switch"); Object.assign(fake.menu.call, { state: "error", error: "Room is full." }); sync(); fake.slow = false;
assert.equal(nav.view, "rooms"); assert.ok(screen().text.includes("Room is full.")); back({}); Object.assign(fake.menu.call, call, { error: "" }); sync();
// And when the call breaks while the question is still open.
press("rooms"); press("room-103"); assert.equal(nav.view, "switch"); Object.assign(fake.menu.call, { state: "error", error: "Connection lost." }); sync();
assert.equal(nav.view, "rooms"); assert.ok(screen().text.includes("Connection lost.")); back({}); Object.assign(fake.menu.call, call, { error: "" }); sync();
// A refusal that arrives after you moved on is not shown on the new page.
fake.held = []; fake.refuse = "Not in a call."; press("mic"); press("rooms"); settleAll(); fake.refuse = null; assert.equal(nav.view, "rooms");
assert.equal(state.error, ""); back({}); sync();
// A call with one friend is in no list: Rooms starts at its first row.
Object.assign(fake.menu.call, { channel: "900", guild: "", name: "Bob" }); sync(); press("rooms"); assert.equal(nav.cursor, "room-101"); assert.ok(screen().tap[nav.cursor]);
nav.cursor = "server-10"; press("server-10"); assert.equal(nav.cursor, "room-101"); back({}); back({}); Object.assign(fake.menu.call, call); sync();
// A closed menu asks for nothing, not even when a late answer arrives.
fake.held = []; sync(); ui.open = false; press("mic"); const asked = fake.held.length; settleAll(); assert.equal(asked, 2); assert.equal(fake.gets, 0, "no request after closing"); ui.open = true; sync();
if (state.muted) press("mic");

// A restarted core has another key; the first refusal asks for it again.
sandbox.__dcordKey("cd".repeat(32)); sync(); assert.equal(fake.lists, 2, "a new core: its list comes with its first values"); state.name = ""; sync(); assert.equal(state.name, "Room 2");

// Settings: every setting the core lists is there, changes and is saved, with no code of its own here.
assert.equal(fake.lists, 2, "the list is asked for once from each core: a new key is a new core");
press("settings"); state.live = false; assert.deepEqual(Object.keys(screen().tap), ["back", "set-Voice", "set-Go Live", "set-Overlay", "set-Alerts", "set-Extras", "status"]);
press("set-Go Live");
pick("pref-golive_quality", 2); assert.equal(state.prefs["pref-golive_quality"], 2);
press("pref-golive_quality"); assert.equal(back({}), false); assert.equal(screen().picker.open, false, "Circle closes the list first"); assert.equal(nav.view, "set-Go Live");
press("pref-golive_bitrate"); assert.equal(nav.picker, "pref-golive_quality", "no second list while one is closing");
back({}); assert.equal(screen().picker, null, "a list Sony never finished closing is dropped"); assert.equal(nav.view, "set-Go Live");
press("pref-golive_quality"); screen().picker.onItemSelect({ nativeEvent: { position: 1 } }); assert.equal(screen().picker.open, false, "a choice alone closes the list"); assert.equal(state.prefs["pref-golive_quality"], 1);
screen().picker.onClose({}); assert.equal(screen().picker, null);
state.live = true; for (const id of ["pref-golive_quality", "pref-golive_bitrate"]) { press(id); assert.equal(screen().picker, null, id + " is locked while live"); } state.live = false;
// 720p sends at most 10 Mbit/s, 1080p 20: the list offers what the stream can do.
pick("pref-golive_quality", 2); pick("pref-golive_bitrate", 19); assert.deepEqual(lastPost(), ["/api/prefs", { golive_bitrate: 19 }]); assert.ok(screen().text.includes("20 Mbit/s"));
pick("pref-golive_quality", 0); press("pref-golive_bitrate"); assert.equal(screen().picker.contextItems.length, 10); assert.equal(screen().picker.initialFocusItem.itemIndex, 9); assert.ok(screen().text.includes("10 Mbit/s"));
screen().picker.onItemSelect({ nativeEvent: { position: 0 } }); screen().picker.onClose({}); assert.ok(screen().text.includes("Auto")); back({});
const seen = [];
for (const page of ["set-Voice", "set-Go Live", "set-Overlay", "set-Alerts", "set-Extras"]) {
  press(page);
  for (;;) {
    const id = nav.cursor, tap = screen().tap[id], before = state.prefs[id]; seen.push(id); tap.onFocus();
    const set = settings.flatMap((g) => g.rows).find((q) => "pref-" + q.key === id);
    assert.ok(screen().text.includes(set.help), `${id}: no help`);
    if (set.type !== "device") { // those: below
      if (tap.onLeftKeyDown) { tap[before ? "onLeftKeyDown" : "onRightKeyDown"]({}); runTimers(250); }
      else { tap.onPress(); if (screen().picker) choose(((before || 0) + 1) % screen().picker.contextItems.length); }
      assert.notEqual(state.prefs[id], before, `${id} did not change`);
      assert.deepEqual(lastPost(), ["/api/prefs", { [id.slice(5)]: state.prefs[id] }], `${id} was not saved`);
    }
    const ids = Object.keys(screen().tap), next = ids[ids.indexOf(id) + 1]; // Down
    if (screen().tap[id].onDownKeyDown) screen().tap[id].onDownKeyDown({}); else if (next) nav.cursor = next; else break;
  }
  back({});
}
assert.deepEqual(seen.slice().sort(), settings.flatMap((g) => g.rows).map((q) => "pref-" + q.key).filter((k) => k !== "pref-later").sort(), "all of them, and nothing of an unknown kind");
back({}); assert.equal(nav.view, "home");

{
// Microphone and output: the devices that are there, saved in one request with their USB numbers.
press("settings"); const quiet = fake.last; press("set-Voice"); assert.ok(!quiet.includes("audio=1") && fake.last.includes("audio=1"), "asked for by the page that shows them");
const names = () => Array.from(screen().picker.contextItems, (x) => x.props.label), send = (id, i) => { press(id); choose(i); return lastPost(); };
assert.ok(screen().text.includes("Automatic (Bob\u2019s Buds)") && screen().text.includes("Automatic (TV / Controller)"));
press("pref-output"); assert.deepEqual(names(), ["Automatic (TV / Controller)", "TV / Controller", "Desk DAC", "Desk DAC", "USB audio", "Odd \u00ff|,"], "a name that is not UTF-8 breaks nothing");
assert.equal(new Set(screen().picker.contextItems.map((x) => x.props.key)).size, 6, "two headsets with one name");
choose(3); assert.deepEqual(lastPost(), ["/api/prefs", { usb_out_vid: 10, usb_out_pid: 21, speaker: 4 }]);
press("pref-output"); assert.deepEqual(Array.from(screen().picker.contextItems, (x) => x.props.checked), [false, false, false, true, false, false]); assert.equal(screen().picker.initialFocusItem.itemIndex, 3); choose(3);
assert.deepEqual(send("pref-input", 2), ["/api/prefs", { microphone: 3 }]); assert.deepEqual(send("pref-output", 0), ["/api/prefs", { speaker: 0 }]);
// Unplugged while the list is open: the list stays, the choice goes by the device, never by its place.
press("pref-output"); gear.out.splice(2, 1); sync(); assert.equal(names().length, 6); choose(3); assert.deepEqual(lastPost()[1], { usb_out_vid: 10, usb_out_pid: 21, speaker: 4 });
press("pref-output"); assert.equal(names().length, 5); gear.out.splice(2, 1); sync(); const before = fake.posts.length; choose(2);
assert.equal(fake.posts.length, before, "nothing is saved for a device that is gone"); assert.ok(screen().text.includes("That device is no longer connected."));
// Another Bluetooth headset in its place is not the one that was picked.
press("pref-input"); gear.in[2] = "3.0.0~Cy%E2%80%99s Buds"; sync(); choose(2); assert.equal(fake.posts.length, before); assert.ok(screen().text.includes("That device is no longer connected."));
press("pref-output"); screen().picker.onItemSelect({ nativeEvent: { position: 0.5 } }); screen().picker.onClose({}); assert.equal(fake.posts.length, before, "no such row");
// A list that cannot be read costs only the list.
for (const cut of ["0.0.0.0;in:0", "0.0.0.0;in:0:0.0.0~Automatic;out:1:0.0.0~Automatic,4.10.21"]) {
  gear.cut = cut; fake.menu.prefs.mic_gain ^= 1; sync(); assert.equal(state.prefs["pref-mic_gain"], fake.menu.prefs.mic_gain, "the rest of the answer counts"); press("pref-output"); assert.equal(screen().picker, null, "nothing to choose from");
}
gear.in = ["0.0.0~Automatic", "1.0.0~TV / Controller"]; gear.cut = ""; sync();
// A choice that is reported after the list was given up still means the device it showed.
press("pref-output"); const late = screen().picker; back({}); runTimers(1000); assert.equal(screen().picker, null); gear.out.splice(1, 0, "3.0.0~Buds"); sync();
late.onItemSelect({ nativeEvent: { position: 1 } }); assert.deepEqual(lastPost()[1], { speaker: 1 }); gear.out.splice(1, 1); sync();
// TV / Controller without the overlay says so.
const needs = () => screen().text.some((t) => t.startsWith("TV / Controller needs")); nav.cursor = "pref-output"; assert.equal(needs(), false);
for (const overlay of ["off", "stopped"]) { gear.overlay = overlay; sync(); assert.equal(needs(), true); } nav.cursor = "pref-input"; assert.equal(needs(), false); gear.overlay = "running";
// Unplugged while another page was open: nothing to choose until this visit's list is there.
back({}); assert.ok(gear.out.some((x) => x.endsWith("USB audio"))); gear.out = gear.out.filter((x) => !x.endsWith("USB audio")); fake.held = []; press("set-Voice"); press("pref-output"); assert.equal(screen().picker, null, "the list of the last visit");
settleAll(); press("pref-output"); assert.ok(names().length > 1 && !names().includes("USB audio")); screen().picker.onClose({});
// An answer to the last visit that comes only now does not bring its list back.
const kept = gear.out; gear.out = [...kept, "4.30.40~USB audio"]; fake.held = []; sync(); back({}); gear.out = kept; press("set-Voice"); release(); press("pref-output"); assert.equal(screen().picker, null, "an answer to the last visit");
settleAll(); press("pref-output"); assert.ok(names().length > 1 && !names().includes("USB audio")); screen().picker.onClose({});
back({}); back({}); assert.equal(nav.view, "home");
}

// A setting may be called what a button is called.
press("settings"); press("set-Alerts"); const toggles = fake.posts.length; press("pref-mic"); assert.equal(fake.posts.length, toggles + 1); assert.deepEqual(lastPost(), ["/api/prefs", { mic: 0 }]);
// A setting goes out with the PS5 user it was shown for.
fake.menu.prefs.user = 7; sync(); press("pref-mic"); assert.deepEqual(lastPost(), ["/api/prefs", { mic: 1, user: 7 }]);
// Another PS5 user: a level still moving and a list still open were the last one's, and go to nobody.
{ const sent = fake.posts.length, before = fake.menu.prefs.mic_gain; back({}); press("set-Voice"); screen().tap["pref-mic_gain"].onRightKeyDown({}); assert.equal(state.prefs["pref-mic_gain"], before + 1);
  fake.menu.prefs.user = 8; fake.menu.prefs.mic_gain = 8; sync(); assert.equal(state.prefs["pref-mic_gain"], 8); runTimers(250); assert.equal(fake.posts.length, sent);
  screen().tap["pref-mic_gain"].onRightKeyDown({}); runTimers(250); assert.deepEqual(lastPost(), ["/api/prefs", { mic_gain: 9, user: 8 }]);
  back({}); press("set-Go Live"); press("pref-golive_quality"); const list = screen().picker, open = fake.posts.length; assert.ok(list);
  fake.menu.prefs.user = 9; sync(); assert.equal(screen().picker, null); list.onItemSelect({ nativeEvent: { position: 2 } }); runTimers(250); assert.equal(fake.posts.length, open);
  back({}); press("set-Voice"); fake.menu.prefs.user = -1; sync(); screen().tap["pref-mic_gain"].onLeftKeyDown({}); runTimers(250); assert.deepEqual(lastPost(), ["/api/prefs", { mic_gain: 8, user: -1 }]);
  // The same for a device, and the devices shown for the last user are not shown to the next one.
  fake.menu.prefs.user = 7; sync(); press("pref-output"); choose(1); assert.deepEqual(lastPost(), ["/api/prefs", { speaker: 1, user: 7 }]);
  press("pref-output"); const theirs = screen().picker, held = fake.posts.length; assert.ok(theirs); fake.menu.prefs.user = 8; fake.menu.prefs.speaker = 0; sync();
  assert.equal(screen().picker, null); assert.equal(state.audio.output.at, 0); theirs.onItemSelect({ nativeEvent: { position: 1 } }); assert.equal(fake.posts.length, held);
  delete fake.menu.prefs.user; sync(); screen().tap["pref-mic_gain"].onRightKeyDown({}); runTimers(250); assert.deepEqual(lastPost(), ["/api/prefs", { mic_gain: 9 }], "a core that does not say");
  fake.menu.prefs.mic_gain = before; back({}); press("set-Alerts"); }
// A restarted core without the open page: back home, not a broken menu.
press("back"); press("set-Extras"); settings.pop(); sandbox.__dcordKey("ef".repeat(32)); sync(); sync(); assert.equal(nav.view, "home"); assert.equal(ui.broken, false);
press("settings"); assert.ok(!screen().tap["set-Extras"]); back({});
press("voice"); press("leave"); press("exit");
assert.equal(fake.posts.at(-1)[0], "/api/voice/leave"); assert.equal(icon(), "dock.png"); assert.equal(state.connected || state.live, false); assert.equal(nav.view, "home");
assert.deepEqual(Object.keys(screen().tap), ["rooms", "chat", "settings"]);
press("rooms"); nav.cursor = "server-10"; press("server-10"); press("room-101"); assert.equal(state.connected, true); assert.equal(nav.view, "voice");
Object.assign(fake.menu.call, { state: "idle", channel: "", people: [] }); sync(); assert.equal(nav.view, "home", "a call that ended elsewhere leaves its page");
// Messages: Recent, Friends and Servers.
while (nav.view !== "home") back({});
assert.ok(screen().text.includes("2"), "unread chats on home"); press("chat"); sync();
assert.deepEqual(Object.keys(screen().tap), ["back", "friends", "guilds", "chat-20", "chat-11", "chat-21"]); assert.equal(nav.cursor, "chat-20");
assert.deepEqual(["Recent", "Friends", "Servers", "1 server", "Bob", "#news", "3 online"].filter((t) => !screen().text.includes(t)), []);
screen().square({}); assert.equal(nav.cursor, "friends"); press("friends"); assert.equal(nav.cursor, "friend-1");
assert.ok(["Online", "Playing Chess", "Do Not Disturb"].every((t) => screen().text.includes(t))); screen().square({}); assert.equal(nav.cursor, "friend-4"); assert.ok(screen().text.includes("Offline"));
back({}); press("guilds"); assert.equal(nav.cursor, "guild-10"); press("guild-10"); sync(); assert.equal(nav.cursor, "chat-600"); assert.ok(screen().text.includes("Text channels"));
for (let i = 1; i < 14; i++) { const t = screen().tap[nav.cursor]; if (t.onDownKeyDown) t.onDownKeyDown({}); else nav.cursor = "chat-" + (600 + i); assert.equal(nav.cursor, "chat-" + (600 + i)); }
back({}); assert.equal(nav.cursor, "guild-10"); back({});

// A chat opens at its newest message, marks it read and loads older ones on request.
press("chat-20"); assert.equal(nav.view, "chat"); assert.equal(nav.cursor, "msg-200"); screen(); sync(); assert.deepEqual(talk.acked, { me: fake.menu.me || "", channel: "20", message: "200" });
assert.deepEqual(Object.keys(screen().tap).filter((k) => k.startsWith("msg-")), ["msg-196", "msg-197", "msg-198", "msg-199", "msg-200"]);
for (let i = 199; i >= 171; i--) { const t = screen().tap[nav.cursor]; if (t.onUpKeyDown) t.onUpKeyDown({}); else nav.cursor = "msg-" + i; assert.equal(nav.cursor, "msg-" + i); }
screen().tap["msg-171"].onUpKeyDown({}); assert.equal(nav.cursor, "older"); press("older"); assert.equal(nav.cursor, "msg-170"); assert.ok(screen().tap["msg-170"] && screen().tap["msg-166"]);
// Reading further up: a new message does not move them, and what was loaded stays.
const wait = (sec) => { now = (now || Date.now()) + sec * 1000; sync(); };
talk.all[20].push({ ...lines(201, 201)[0], hidden: true }); wait(3); assert.equal(nav.cursor, "msg-170"); const reads = talk.reads; wait(3); wait(3); assert.equal(talk.reads, reads, "a message that is not listed is asked for once");
talk.all[20].push(lines(202, 202)[0]); talk.unread = true; talk.acked = null; wait(3); assert.equal(nav.cursor, "msg-170"); assert.ok(screen().tap["msg-170"]);
wait(3); assert.equal(talk.acked, null, "further up: the new message was not seen");
press("msg-170"); assert.equal(nav.view, "message"); assert.ok(screen().text.includes("Line 170")); wait(3); assert.equal(talk.acked, null, "nor in a single message"); back({}); assert.equal(nav.cursor, "msg-170");
press("back"); press("chat-20"); assert.equal(nav.cursor, "msg-202"); screen(); wait(1); assert.deepEqual(talk.acked, { me: fake.menu.me || "", channel: "20", message: "202" });
talk.all[20].push(lines(203, 203)[0]); wait(3); assert.equal(nav.cursor, "msg-203", "at the end the view follows");
// Rows that move take the focus with them, but nothing takes it from the message box.
screen(); nav.refocus = false; screen(); assert.equal(nav.refocus, false); talk.all[20].splice(-2, 1); wait(15); talk.newest = "x"; wait(3); screen(); assert.equal(nav.refocus, true, "a deleted message moves the rows");
talk.all[20].splice(-1, 0, lines(202, 202)[0]); nav.cursor = "compose"; nav.refocus = false; talk.newest = "y"; wait(3); screen(); assert.equal(nav.refocus, false); assert.equal(nav.cursor, "compose"); talk.newest = ""; wait(3);

// An open message stays when so many new ones come that the list lets go of it, and says so when it is deleted.
{ const all = talk.all[20], n = all.length; screen(); press("msg-203"); assert.ok(screen().text.includes("Line 203"));
  all.push(...lines(204, 250)); wait(3); assert.ok(screen().text.includes("Line 203")); assert.ok(!screen().text.includes("This message was deleted."));
  back({}); screen(); press("msg-250"); assert.ok(screen().text.includes("Line 250")); all.pop(); talk.edits++; wait(3); assert.ok(screen().text.includes("This message was deleted."));
  all.push(...lines(251, 300)); wait(3); assert.ok(screen().text.includes("This message was deleted."), "also when the list lets go of its place");
  back({}); all.length = n; talk.edits++; wait(3); }

// An edited message shows its new text and a deleted one goes, with no new message to say so.
{ const all = talk.all[20], at = all.length - 2, old = all[at]; all[at] = { ...old, text: "Edited now" }; talk.edits++; wait(3); assert.ok(screen().text.includes("Edited now"));
  all.splice(at, 1); talk.edits++; wait(3); assert.ok(!screen().text.includes("Edited now")); const n = talk.reads; wait(3); assert.equal(talk.reads, n, "asked for once"); all.splice(at, 0, old); talk.edits++; wait(3); }

// Writing: once, to the chat it was typed in, and never lost.
const box = () => { let found; (function walk(el) { if (Array.isArray(el)) return el.forEach(walk); if (!el || typeof el !== "object") return; if (el.type === "TextInput") found = el.props; walk(el.props.children); })(renderTree(btnEl.props.getMenu(), stateStore)); return found; };
press("send"); assert.equal(talk.sent.length, 0, "nothing to send");
// Another account signs in: the menu goes home and the draft is gone.
fake.menu.me = "1"; wait(1); box().onChangeText("from the first account"); wait(1); screen(); assert.equal(box().defaultValue, "from the first account"); assert.equal(nav.view, "chat");
const lateKeyboard = box().onSubmitEditing; fake.menu.me = "2"; wait(1); lateKeyboard(); assert.equal(talk.sent.length, 0, "not from the second"); assert.equal(nav.view, "home"); press("chat"); wait(1); press("chat-20"); screen(); assert.equal(box().defaultValue, "");
// Signed out for a moment: off the screen, but the same account gets its draft back.
box().onChangeText("still mine"); fake.menu.me = ""; wait(1); assert.equal(nav.view, "home"); fake.menu.me = "2"; wait(1); press("chat"); wait(1); press("chat-20"); screen(); assert.equal(box().defaultValue, "still mine"); box().onChangeText("");
// The oldest message of a short chat goes too.
{ const all = talk.all[20]; talk.all[20] = lines(901, 903); wait(3); press("back"); press("chat-20"); wait(3); assert.ok(screen().text.includes(talk.all[20][0].text)); const gone = talk.all[20].shift(); talk.edits++; wait(3); assert.ok(!screen().text.includes(gone.text));
  // Also one behind messages that are not listed.
  talk.all[20] = lines(801, 835); press("back"); press("chat-20"); wait(3); talk.all[20][4].hidden = talk.all[20][5].hidden = true; talk.all[20].splice(6, 1); talk.edits++; wait(3);
  const seen = []; for (let i = 0; i < 40 && nav.cursor !== "older"; i++) { const t = screen().tap, ids = Object.keys(t).filter((k) => k === "older" || k.startsWith("msg-")); if (t[nav.cursor].onUpKeyDown) t[nav.cursor].onUpKeyDown({}); else nav.cursor = ids[ids.indexOf(nav.cursor) - 1]; seen.push(nav.cursor); } assert.ok(seen.includes("msg-808") && !seen.includes("msg-807"), seen.join());
  talk.all[20] = all; press("back"); press("chat-20"); wait(3); }

box().onChangeText("hello there "); fake.held = []; box().onSubmitEditing(); press("send"); box().onSubmitEditing();
assert.equal(talk.sent.length, 1, "pressed three times, sent once"); assert.deepEqual({ ...talk.sent[0], nonce: 0 }, { me: "2", channel: "20", content: "hello there", nonce: 0 }); assert.match(talk.sent[0].nonce, /^\d{10,25}$/); assert.ok(screen().text.includes("Sending\u2026"));
let held = fake.held; fake.held = null; held.forEach((f) => f()); assert.equal(box().defaultValue, ""); assert.equal(nav.cursor, "compose");
talk.status = 403; box().onChangeText("kept"); press("send"); assert.ok(screen().text.includes("You can't send messages here.")); assert.equal(box().defaultValue, "kept", "Discord's refusal inside a 200");
talk.status = 200; fake.down = true; press("send"); assert.ok(screen().text.some((t) => t.startsWith("No answer. It may have been sent"))); assert.equal(talk.sent.length, 2); fake.down = false; assert.equal(box().defaultValue, "kept");
// Leaving while it is on its way: the failure is still told, and the text waits in its own chat.
fake.held = []; talk.status = 500; press("send"); back({}); held = fake.held; fake.held = null; held.forEach((f) => f()); assert.ok(screen().text.some((t) => t.startsWith("Bob: Not sent"))); talk.status = 200;
// The next chat starts empty, and a late answer for the one before does not land in it.
fake.held = []; press("chat-20"); back({}); press("chat-21"); held = fake.held; fake.held = null; held.reverse().forEach((f) => f());
assert.equal(box().defaultValue, ""); assert.ok(!Object.keys(screen().tap).some((k) => k.startsWith("msg-"))); assert.ok(screen().text.includes("No messages yet.")); back({});
press("chat-11"); assert.equal(box(), undefined, "read only"); assert.ok(screen().text.includes("You can't send messages in this channel.")); back({});
talk.status = 403; press("chat-21"); assert.ok(screen().text.includes("You can't read this chat.")); const tries = talk.reads; wait(60); assert.equal(talk.reads, tries, "not asked again"); talk.status = 200; back({});
// Opened again while a message is on its way: not sent twice, and the failure is told in the chat.
press("chat-20"); const sentSoFar = talk.sent.length; fake.held = []; press("send"); held = fake.held; fake.held = null; back({}); press("chat-20"); press("send"); assert.equal(talk.sent.length, sentSoFar + 1);
held.forEach((f) => f()); assert.equal(box().defaultValue, "", "sent: the box is empty in the chat opened again");
box().onChangeText("kept"); talk.status = 500; press("send"); wait(3); talk.status = 200; wait(15); assert.ok(screen().text.includes("Not sent. Try again."), "a reload does not hide that it was not sent");
// Pictures that arrive after the messages, then no more asking.
{ talk.all[20].push({ ...lines(205, 205)[0], who: "77", hash: "ab", icon: "" }); wait(3); wait(1); assert.ok(fake.last.endsWith("&faces=77_ab"));
  fake.menu.faces = { 77: "77_new" }; wait(1); delete fake.menu.faces; wait(1); assert.ok(!fake.last.includes("faces")); talk.all[20].pop(); wait(3); }
// Text the console's font lacks: drawn by the core, once for each look, a picture a line.
{ const say = (text) => { talk.all[20].push({ ...lines(205, 205)[0], text }); wait(3); screen(); runTimers(0); const s = screen(); talk.all[20].pop(); return s; };
  const long = "\u0d2e\u0d1a\u0d4d\u0d1a\u0d3e\u0d28\u0d47 ".repeat(20); talk.asked = [];
  let s = say(long); assert.deepEqual(s.drawn, [["p160-0.png", 90, 43], ["p160-1.png", 90, 43]]); assert.ok(!s.text.includes(long));
  assert.deepEqual(talk.asked, [{ text: long, size: 24, bold: false, color: 0xf8f9ff, width: 1045, lines: 2 }]); screen(); runTimers(0); assert.equal(talk.asked.length, 1, "asked for once"); wait(3);
  // A picture that is gone is drawn once more, then the label shows.
  talk.all[20].push({ ...lines(205, 205)[0], text: long }); wait(3); screen(); const gone = screen().failing; gone[0](); gone[1](); assert.equal(screen().drawn.length, 0); runTimers(0); assert.equal(talk.asked.length, 2);
  assert.equal(screen().drawn.length, 2); screen().failing[1](); runTimers(0); assert.equal(talk.asked.length, 2); assert.ok(screen().text.includes(long)); talk.all[20].pop(); wait(3);
  // Drawn again and all of it seen: the next time it is gone, it is drawn again too.
  { const again = "\u0d05".repeat(150), asked = () => talk.asked.length; talk.all[20].push({ ...lines(205, 205)[0], text: again }); wait(3); screen(); runTimers(0); const first = asked();
    for (let i = 1; i < 4; i++) { screen().failing[0](); runTimers(0); assert.equal(asked(), first + i); screen().loaded.forEach((f) => f()); }
    // Another account: what is on its way is dropped, and nothing drawn is kept.
    assert.equal(talk.from, fake.menu.me); const me = fake.menu.me; screen().failing[0](); screen(); fake.held = []; runTimers(0); const late = fake.held; fake.held = null;
    fake.menu.me = ""; wait(1); late.forEach((f) => f()); assert.equal(nav.view, "home"); fake.menu.me = me; wait(1); press("chat"); wait(1); press("chat-20"); const count = asked(); screen(); runTimers(0); assert.equal(asked(), count + 1, "drawn anew"); talk.all[20].pop(); wait(3); }
  // One line loaded twice is not both lines: the second gives up as before.
  { const two = "\u0d06".repeat(150), asked = () => talk.asked.length; talk.all[20].push({ ...lines(205, 205)[0], text: two }); wait(3); screen(); runTimers(0); const first = asked(); assert.equal(screen().drawn.length, 2);
    screen().failing[1](); runTimers(0); assert.equal(asked(), first + 1); screen().loaded[0](); screen().loaded[0](); screen().failing[1](); runTimers(0); assert.equal(asked(), first + 1); assert.ok(screen().text.includes(two)); talk.all[20].pop(); wait(3); }
  s = say("broken \u05e9"); assert.ok(s.text.includes("broken \u05e9") && !s.drawn.length, "the label when it can't be drawn"); wait(3);
  assert.equal(say("\u0928".repeat(5000)).drawn.length, 2); assert.equal(talk.asked.at(-1).text.length, 400); wait(3);
  for (const plain of ["\u041f\u0440\u0438\u0432\u0435\u0442", "\u65e5\u672c\u8a9e", "\ud55c\uad6d\uc5b4", "\u0627\u0644\u0639\u0631\u0628\u064a\u0629", "\u0e44\u0e17\u0e22"]) { assert.ok(say(plain).text.includes(plain)); wait(3); } }
// Access lost later on: asked once, then left alone. And read only up to what was loaded.
talk.unread = true; talk.newest = "999"; talk.acked = null; wait(3); wait(12); assert.equal(talk.acked, null, "not drawn yet");
press("msg-203"); assert.equal(nav.view, "message"); screen(); wait(12); assert.equal(talk.acked, null, "a single message, opened from the end"); back({}); screen();
talk.lost = 1; wait(12); wait(1); assert.equal(talk.lost, 2, "a failed one waits a little"); talk.lost = 0; wait(12); assert.deepEqual(talk.acked, { me: fake.menu.me || "", channel: "20", message: "203" }); talk.newest = "";
talk.unread = true; talk.refused = 404; talk.lost = 1; talk.all[20].push(lines(204, 204)[0]); wait(3); screen(); wait(12); wait(12); wait(12); assert.equal(talk.lost, 2, "a refused one is not sent again");
talk.unread = false; talk.refused = talk.lost = 0; talk.all[20].pop(); wait(3); screen();
talk.status = 403; talk.all[20].push(lines(204, 204)[0]); wait(15); const lost = talk.reads; wait(15); wait(15); assert.equal(talk.reads, lost); talk.status = 200; talk.all[20].pop(); back({});
// A friend you never wrote to: Discord makes the chat first.
press("friends"); talk.status = 500; press("friend-3"); assert.ok(screen().text.includes("Could not open this chat.")); assert.equal(nav.view, "friends");
talk.status = 200; press("friend-3"); assert.equal(nav.view, "chat"); assert.ok(screen().text.includes("Cy")); back({}); press("friend-2"); assert.equal(nav.cursor, "msg-203"); assert.equal(box().defaultValue, "kept");
back({}); back({}); back({}); assert.equal(nav.view, "home"); now = null;
ui.open = false;

// Offline while the core is down: its line must keep changing. answer: what the worker says to a pull.
const pullAt = (sec, line) => { now = 1e6 + sec * 1000; answer = line; sandbox.__dcordPanel.pull(); return shown(); };
const shown = () => JSON.stringify(barEl.props.unfilteredFunctionControls[1].Component().props.getIcon({})).match(/status-(\w+)/)[1];
state.live = false;
assert.equal(pullAt(0), "online"); assert.equal(pullAt(2), "online", "no link: demo status");
assert.equal(pullAt(4, "3|-1|o|"), "online", "one line proves nothing");
assert.equal(pullAt(6, "3|-1|o|"), "offline", "a dead core's line does not change"); assert.ok(screen().text.includes("Offline")); assert.ok(screen().tap.again);
assert.equal(pullAt(8, "3|-2|od|"), "dnd", "your own Discord status");
assert.equal(pullAt(10, "3|-3|oi|"), "idle"); assert.equal(pullAt(12, "3|-4|on|"), "offline", "invisible"); assert.equal(pullAt(14, "3|-5|oo|"), "online");
assert.equal(pullAt(16, "3|-6|o|"), "online", "a core without the status letter");
assert.equal(pullAt(18, ""), "online", "one missed read"); assert.equal(pullAt(20, "3|-6|o|"), "online");
assert.equal(pullAt(24, "3|-6|o|"), "online"); assert.equal(pullAt(27, "3|-6|o|"), "offline", "beat stopped");
assert.equal(pullAt(29, "3|-7|o|"), "online"); assert.equal(pullAt(31, "3|x|o|0||"), "offline", "clean quit shows at once");
assert.equal(pullAt(33, "3|-8|o|"), "online");
assert.equal(pullAt(60, "3|-8|o|"), "online", "hidden for a while: same digit is no proof"); assert.equal(pullAt(62, "3|-9|o|"), "online");
for (const t of [64, 66, 68, 70]) assert.equal(pullAt(t), "online"); assert.equal(pullAt(73), "offline", "nothing answers any more");
assert.equal(pullAt(75, "3|-1|o|"), "online"); assert.equal(pullAt(100), "online", "resumed, no answer yet");
assert.equal(pullAt(102, "3|-2|o|"), "online", "first answer after a gap proves nothing"); assert.equal(pullAt(104, "3|-3|o|"), "online");
assert.equal(pullAt(106, "3|x|o|0||"), "offline"); assert.equal(pullAt(108, "3|c7"), "offline", "a cut line is no beat");

// With the menu closed the state line alone drives the icon.
pullAt(110, "3|c1|mo|0|||Room|"); pullAt(112, "3|c2|mo|0|||Room|"); assert.equal(icon(), "dock-muted.png");
pullAt(113, "3|j5|oo|0|||Room|"); assert.equal(icon(), "dock-mic.png", "joining"); assert.equal(spoken(), "Online, Connecting");
pullAt(113.5, "3|c5|oo|0|||Room|"); assert.equal(spoken(), "Online, Connected");
assert.equal(pullAt(114, "3|c3|do|0|18:42|2|Room|"), "live"); assert.equal(icon(), "dock-deaf.png");
pullAt(116, "3|-4|oo|0||0||"); assert.equal(icon(), "dock.png");
// A core that dies in a call leaves its last line behind: no call comes back from it, not after a pause either.
for (const me of ["o", "m", "d"]) {
  const dead = "3|c5|" + me + "o|0|18:42|2|Room|", gone = (t, why) => { pullAt(t, dead); assert.equal(icon() + " " + spoken(), "dock.png Offline", me + " " + why); };
  pullAt(116.1, "3|c4|oo|0||0||"); assert.equal(pullAt(116.2, dead), "live");
  for (const t of [120, 124]) assert.equal(pullAt(t, dead), "live"); // not over the 10 s yet
  gone(128, "timed out"); gone(130, "the same line again"); gone(160, "first line after a pause"); gone(162, "second line after a pause");
  assert.equal(pullAt(164, "3|c6|mo|0||0|Room|"), "online", "back at once"); assert.equal(icon(), "dock-muted.png");
  now = 1e6 + 116000; pullAt(116, "3|-4|oo|0||0||"); pullAt(116.05, "3|-5|oo|0||0||");
}

// A late event of an earlier list leaves the next one alone.
nav.view = "set-Go Live"; press("pref-golive_quality"); const old = screen().picker; back({}); back({}); nav.view = "settings"; press("status");
old.onClose({}); old.onItemSelect({ nativeEvent: { position: 0 } }); assert.equal(screen().picker?.open, true);
screen().picker.onItemSelect({ nativeEvent: { position: null } }); assert.equal(typeof state.status, "number"); screen().picker.onClose({});

// A status Discord did not take: said so, and the one that still counts is shown again.
{
  const was = state.status, no = "Couldn't save your status. Your previous status is still active.";
  ui.open = true; fake.refuse = no; press("status"); screen().picker.onItemSelect({ nativeEvent: { position: was === 3 ? 0 : 3 } }); screen().picker?.onClose({}); sync();
  assert.ok(screen().text.includes(no)); fake.refuse = null;
  pullAt(118, "3|-4|oo|0||0||"); assert.equal(state.status, was, "not held for a pick that was refused");
  // The same with the menu closed before the answer: its icon must not go on showing the pick.
  fake.held = []; fake.refuse = no; press("status"); screen().picker.onItemSelect({ nativeEvent: { position: was === 3 ? 0 : 3 } }); assert.notEqual(state.status, was);
  screen().picker?.onClose({}); ui.open = false; const late = fake.held; fake.held = null; late.forEach((f) => f()); fake.refuse = null;
  pullAt(119, "3|-4|oo|0||0||"); assert.equal(state.status, was, "nor with the menu closed");
  // The first of two picks fails after the second one started: the second stays, and no word about the first.
  const choose = (n) => { press("status"); screen().picker.onItemSelect({ nativeEvent: { position: n } }); screen().picker?.onClose({}); };
  const unsure = "Couldn't confirm your status. Check it in Discord on another device.";
  ui.open = true; fake.held = []; fake.refuse = no; choose(3); const older = fake.held; fake.held = []; fake.refuse = null; choose(2); const newer = fake.held;
  fake.held = null; older.forEach((f) => f()); assert.ok(!screen().text.includes(no)); assert.equal(state.status, 2);
  pullAt(119.1, "3|-5|oo|0||0||"); assert.equal(state.status, 2, "held for the newer pick");
  newer.forEach((f) => f()); pullAt(119.2, "3|-4|od|0||0||"); assert.equal(state.status, 2);
  // Discord takes long: the menu still loads, and a wait that ran out does not say "try again".
  fake.held = []; choose(0); fake.held = null; fake.last = ""; sync(); assert.ok(fake.last, "the menu goes on");
  runTimers(10000); assert.ok(!screen().text.includes(unsure)); runTimers(90000); assert.ok(screen().text.includes(unsure)); pullAt(119.3, "3|-5|oo|0||0||");
}

// Another language: its words come with the list of settings, asked for again when it changes.
ui.open = true; pullAt(120, "3|c9|oo|0||0||"); pullAt(122, "3|c8|oo|0||0||"); pullAt(124, "3|c7|oo|0||0||");
nav.view = "home"; nav.stack.length = 0; state.connected = false;
const speak = (language, words) => { Object.assign(fake.menu, { language, words }); sandbox.__dcordPanel.sync(); sandbox.__dcordPanel.sync(); return screen().text; };
const listed = fake.lists;
assert.ok(speak(8, { Rooms: "\u041a\u043e\u043c\u043d\u0430\u0442\u044b", "{0} live": "\u0412 \u044d\u0444\u0438\u0440\u0435: {0}", "{0} channel": ["{0} one", "{0} few", "{0} many"], Voice: "\u0413\u043e\u043b\u043e\u0441" }).includes("\u041a\u043e\u043c\u043d\u0430\u0442\u044b"));
assert.ok(screen().text.includes("\u0412 \u044d\u0444\u0438\u0440\u0435: 3") && screen().text.includes("Messages"), "a text without a translation stays English");
assert.equal(fake.lists, listed + 1); speak(8, fake.menu.words); assert.equal(fake.lists, listed + 1, "asked for once");
nav.view = "guilds"; state.chats = talk.chats;
for (const [n, form] of [[1, "one"], [2, "few"], [5, "many"], [11, "many"], [21, "one"], [22, "few"], [112, "many"]]) { talk.chats.servers[0].channels = n; assert.ok(screen().text.includes(n + " " + form), n + " " + form); }
nav.view = "settings"; assert.ok(screen().text.includes("\u0413\u043e\u043b\u043e\u0441") && screen().tap["set-Voice"], "ids stay English");
// Only the core's own words are translated, not a person or a group with such a name.
nav.view = "rooms"; const group = (channel, more) => ({ ...room(3, 1), guild: "", channel, name: "Group call", server: "Group call", ...more });
fake.menu.rooms.push(group("202", { names: "You" }), group("203", { names: "You, You", you: true, unnamed: true }));
speak(4, { You: "Du", "Group call": "Gruppenanruf" });
assert.deepEqual(state.rooms.slice(-2).map((q) => [q.name, q.names]), [["Group call", "You"], ["Gruppenanruf", "Du, You"]]);
fake.menu.rooms.length -= 2;
nav.view = "home"; assert.ok(speak(1, undefined).includes("Rooms"));

// Another theme: its colours come with the list of settings too. The default, and a core without themes: the menu's own.
const colours = () => { const all = []; (function walk(el) {
  if (Array.isArray(el)) return el.forEach(walk);
  if (!el || typeof el !== "object") return;
  all.push(el.props.style?.backgroundColor, el.props.style?.color); walk(el.props.children);
})(renderTree(btnEl.props.getMenu(), stateStore)); return all; };
const dress = (theme, colors) => { Object.assign(fake.menu, { theme, colors }); sandbox.__dcordPanel.sync(); sandbox.__dcordPanel.sync(); return colours(); };
nav.view = "home"; const plain = dress(0, undefined), before = fake.lists;
const themed = dress(32, { fill: "#8b6c28", mark: "#f4d38a", disc: "#725921" });
assert.equal(fake.lists, before + 1, "asked for once"); assert.notDeepEqual(themed, plain);
const own = Object.values(sandbox.__dcordPanel.OWN);
for (const view of ["home", "voice", "guilds", "chat", "rooms", "settings", "leave"]) { nav.view = view; assert.ok(!colours().some((c) => own.includes(c)), view + " keeps a colour of its own"); }
fake.bare = true; const bareAt = fake.lists; dress(33, undefined); // the list is missing from the answers: asked for once an answer, not at once again
assert.ok(fake.lists - bareAt <= 2, "asks without end"); fake.bare = false;
nav.view = "home"; assert.deepEqual(dress(0, undefined), plain); assert.deepEqual(dress(undefined, undefined), plain);

console.log("PASS: capture, injection, Customize guard, rooms, settings, and every menu view");
