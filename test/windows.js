"use strict";
const assert = require("node:assert/strict");
const { setTimeout: wait } = require("node:timers/promises");
const { app, BrowserWindow, screen } = require("electron");
const glass = require("..");

async function until(predicate, message) {
  for (let n = 0; n < 100; n++) {
    if (predicate(glass.native._stats())) return;
    await wait(50);
  }
  throw Error(message);
}

app.whenReady().then(async () => {
  let win;
  let code = 0;
  try {
    assert.ok(glass.isSupported(), "Requires Windows and Direct3D 11");
    win = new BrowserWindow({
      show: false, width: 440, height: 220, frame: false,
      backgroundMaterial: "acrylic", backgroundColor: "#00000000",
    });
    await win.loadURL("data:text/html,<title>LiquidWindows test</title>");
    const detach = glass.attach(win);
    assert.equal(typeof detach, "function");
    assert.equal(glass.native._stats().panels, 0);
    win.showInactive();
    await until(s => s.embeddedPanels === 1 && s.renders && s.magGrabs, "No glass rendered");
    const start = glass.native._stats().renders;
    const bounds = win.getBounds();
    win.setPosition(bounds.x + 30, bounds.y + 30);
    win.setSize(480, 240);
    await until(s => s.renders > start, "No redraw");
    win.hide();
    await wait(100);
    win.showInactive();
    await wait(150);
    // As wide as two screens. Windows' magnifier used to end the app here.
    const wide = glass.native._stats().renders, all = screen.getAllDisplays().map(d => d.bounds);
    const left = Math.min(...all.map(b => b.x)), right = Math.max(...all.map(b => b.x + b.width));
    win.setBounds({ x: left, y: bounds.y, width: right - left, height: 200 });
    await until(s => s.renders > wide, "No redraw at full width");
    await wait(400);
    // Three pieces in one window, one with boxes, all inside it.
    win.setBounds({ ...bounds, width: 480, height: 240 });
    const side = glass.attach(win, { width: 120, boxes: [{ x: 10, y: 10, width: 60, height: 40, cornerRadius: 8 }] });
    const strip = glass.attach(win, { x: 120, height: 32 });
    await until(s => s.embeddedPanels === 3, "Three pieces did not fit in one window");
    assert.equal(side.state(), "live");
    const before = glass.native._stats().renders;
    assert.ok(side.update({ width: 160, boxes: [] }) && strip.update({ x: 160 }));
    await until(s => s.renders > before, "No redraw after an update");
    side();
    strip();
    await until(s => s.panels === 1, "A piece leaked on detach");
    assert.equal(side.update({ x: 1 }), false);
    detach();
    detach();
    await until(s => s.panels === 0, "Panel leaked on detach");
    assert.ok(glass.attach(win, { hideFromCapture: true }));
    assert.ok(win.isContentProtected());
    win.destroy();
    await until(s => s.panels === 0, "Panel leaked on close");
    console.log("PASS native attach, draw, move, resize, hide, show, detach and close");
  } catch (error) {
    console.error(error);
    code = 1;
  } finally {
    if (win && !win.isDestroyed()) win.destroy();
    glass.native?.shutdown();
    app.exit(code);
  }
});
