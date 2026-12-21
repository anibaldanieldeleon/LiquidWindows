"use strict";
const assert = require("node:assert/strict");
const { EventEmitter } = require("node:events");
const { readFileSync } = require("node:fs");
const { test } = require("node:test");
const vm = require("node:vm");

function fixture(platform = "win32") {
  const calls = [], state = { visible: true, protected: false, maximized: false, scale: 1 };
  const native = {
    isSupported: () => true,
    createPanel(params) { calls.push(["create", params]); return 1; },
    showPanel() { calls.push(["show"]); },
    hidePanel() { calls.push(["hide"]); },
    setPanelBounds() { calls.push(["bounds"]); },
    setPanelParams(id, params) { calls.push(["style", params]); },
    destroyPanel() { calls.push(["destroy"]); },
  };
  const win = Object.assign(new EventEmitter(), {
    isDestroyed: () => false, isVisible: () => state.visible, isMinimized: () => false,
    isMaximized: () => state.maximized, isFullScreen: () => false,
    getContentBounds: () => ({ x: 12, y: 20, width: 400, height: 200 }), getBounds: () => ({}),
    getNativeWindowHandle: () => Buffer.alloc(8),
    isContentProtected: () => state.protected, setContentProtection(v) { state.protected = v; },
  });
  const screen = Object.assign(new EventEmitter(), {
    getDisplayMatching: () => ({ scaleFactor: state.scale }),
    dipToScreenRect: (_, rect) => rect,
  });
  const module = {};
  vm.runInNewContext(readFileSync(require.resolve(".."), "utf8"), {
    module, __dirname: __dirname, process: { platform, arch: "x64" },
    require: id => id.endsWith(".node") ? native : id === "electron" ? { screen } : require(id),
  });
  return { glass: module.exports, state, win, screen, native, calls, events: () => calls.map(c => c[0]) };
}

test("unsupported platform leaves the window alone", () => {
  const { glass, win } = fixture("linux");
  assert.equal(glass.isSupported(), false);
  assert.equal(glass.attach(win), null);
  assert.deepEqual(win.eventNames(), []);
});

test("a hidden window waits for show, follows state and detaches once", () => {
  const { glass, win, state, calls, events } = fixture();
  state.visible = false;
  const detach = glass.attach(win);
  assert.deepEqual(events(), []);
  state.visible = true;
  win.emit("show");
  assert.equal(calls[0][1].excludeFromCapture, false);
  state.maximized = true;
  win.emit("maximize");
  assert.equal(calls.at(-1)[1].cornerRadius, 0);
  state.visible = false;
  win.emit("hide");
  win.emit("closed");
  detach();
  assert.deepEqual(events(), ["create", "show", "style", "hide", "destroy"]);
  assert.deepEqual(win.eventNames(), []);
});

test("a new display scale updates the native lens and radius", () => {
  const { glass, win, state, calls, events } = fixture();
  const detach = glass.attach(win, { cornerRadius: 12 });
  state.scale = 1.5;
  win.emit("move");
  assert.deepEqual(events(), ["create", "show", "destroy", "create", "show"]);
  assert.equal(calls[3][1].dpr, 1.5);
  assert.equal(calls[3][1].cornerRadius, 18);
  detach();
});

test("a scale change in Settings rebuilds the lens without a window event", () => {
  const { glass, win, screen, state, calls, events } = fixture();
  const detach = glass.attach(win);
  state.scale = 2;
  screen.emit("display-metrics-changed", {}, {}, ["scaleFactor"]);
  assert.deepEqual(events(), ["create", "show", "destroy", "create", "show"]);
  assert.equal(calls[3][1].dpr, 2);
  detach();
  assert.deepEqual(screen.eventNames(), []);
});

test("capture protection is restored on detach", () => {
  for (const initial of [true, false]) {
    const { glass, win, state } = fixture();
    state.protected = initial;
    const detach = glass.attach(win, { hideFromCapture: true });
    assert.equal(state.protected, true);
    detach();
    assert.equal(state.protected, initial);
  }
});

test("failed attachment restores capture and removes listeners", () => {
  const { glass, native, win, state } = fixture();
  native.createPanel = () => { throw Error("GPU unavailable"); };
  assert.equal(glass.attach(win, { hideFromCapture: true }), null);
  assert.deepEqual(win.eventNames(), []);
  assert.equal(state.protected, false);
});
