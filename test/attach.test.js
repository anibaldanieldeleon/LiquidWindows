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
    setPanelShapes(id, numbers) { calls.push(["shapes", [...numbers]]); },
    destroyPanel() { calls.push(["destroy"]); },
    isPlain: () => state.plain,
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

const place = ({ x, y, width, height }) => [x, y, width, height];

test("pieces that touch on the page touch on the screen at every scale", () => {
  for (const scale of [1, 1.25, 1.5, 1.75, 2]) {
    const { glass, win, state, calls } = fixture();
    state.scale = scale;
    glass.attach(win, { width: 33 });
    glass.attach(win, { x: 33, y: 7, height: 21 });
    const [left, right] = calls.filter(c => c[0] === "create").map(c => c[1]);
    assert.deepEqual(place(left), [12, 20, Math.round(33 * scale), 200]);
    assert.equal(left.x + left.width, right.x);
    assert.equal(right.x + right.width, 412);
    assert.equal(right.height, Math.round(28 * scale) - Math.round(7 * scale));
  }
});

test("a piece keeps its corners when maximized, and hides outside the window", () => {
  const { glass, win, state, calls, events } = fixture();
  const piece = glass.attach(win, { width: 100 });
  state.maximized = true;
  win.emit("maximize");
  assert.deepEqual(events(), ["create", "show"]);
  assert.ok(piece.update({ x: 390 }));
  assert.ok(piece.update({ x: 400 }));
  assert.ok(piece.update({ x: 0, cornerRadius: 3 }));
  assert.deepEqual(events(), ["create", "show", "bounds", "hide", "bounds", "style", "show"]);
  assert.equal(calls[5][1].cornerRadius, 3);
});

test("boxes reach the lens in pixels, also after a new scale, and can be taken away", () => {
  const { glass, win, state, calls, events } = fixture();
  const piece = glass.attach(win, { boxes: [{ x: 1, y: 2, width: 30, height: 40 }] });
  assert.deepEqual(events(), ["create", "shapes", "show"]);
  assert.deepEqual(calls[1][1], [1, 2, 30, 40, 0, 0, 0, 1e5, 1e5, 0]);
  piece.update({ boxes: [{ x: 1, y: 2, width: 30, height: 40, cornerRadius: 5, dimBright: 0.5, clip: { x: 3, y: 4, width: 10, height: 20 } }] });
  state.scale = 2;
  win.emit("move");
  assert.deepEqual(calls.filter(c => c[0] === "shapes").at(-1)[1], [2, 4, 60, 80, 10, 6, 8, 26, 48, 0.5]);
  piece.update({ blur: 3 });
  piece.update({ boxes: [] });
  assert.deepEqual(events().slice(4), ["destroy", "create", "shapes", "show", "style", "shapes"]);
  assert.deepEqual(calls.at(-1)[1], []);
});

test("wrong numbers are refused and change nothing", () => {
  const { glass, win, state, events } = fixture();
  assert.throws(() => glass.attach(win, { x: "3" }), /x must be a number/);
  assert.throws(() => glass.attach(win, { hideFromCapture: true, boxes: [{ x: 1 }] }), /box y must be a number/);
  assert.equal(state.protected, false);
  assert.deepEqual(win.eventNames(), []);
  const piece = glass.attach(win);
  assert.throws(() => piece.update({ width: NaN }), /width must be a number/);
  assert.throws(() => piece.update({ boxes: Array(65).fill({ x: 0, y: 0, width: 1, height: 1 }) }), /at most 64/);
  assert.ok(piece.update({}));
  assert.ok(piece.update({ x: undefined, blur: undefined, hideFromCapture: true }));
  assert.equal(state.protected, false);
  assert.deepEqual(events(), ["create", "show"]);
});

test("capture protection stays until the last piece that asked for it is gone", () => {
  const { glass, win, state } = fixture();
  const first = glass.attach(win, { width: 50, hideFromCapture: true });
  const second = glass.attach(win, { x: 50, hideFromCapture: true });
  first();
  assert.equal(state.protected, true);
  second();
  assert.equal(state.protected, false);
});

test("a piece says what it shows", () => {
  const { glass, win, state } = fixture();
  const piece = glass.attach(win);
  assert.equal(piece.state(), "live");
  state.plain = true;
  assert.equal(piece.state(), "plain");
  piece();
  assert.equal(piece.state(), "gone");
  assert.equal(piece.update({}), false);
});
