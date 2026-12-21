"use strict";
// LiquidWindows renders a refractive backdrop inside an Electron window.
const path = require("node:path");

function load() {
  if (process.platform !== "win32") return null;
  for (const file of ["build/Release/liquidwindows.node", `prebuilds/win32-${process.arch}/liquidwindows.node`]) {
    try {
      return require(path.join(__dirname, file));
    } catch {}
  }
  return null;
}

const native = load();

// Measured macOS 26 clear glass: 1.7 pt blur, 1.08x saturation, a 20 pt lens band (displacementScale 70).
const DEFAULTS = { cornerRadius: 8, blur: 1.7, displacementScale: 70, saturation: 1.08, hideFromCapture: false };
const EVENTS = ["move", "resize", "maximize", "unmaximize", "minimize", "restore", "show", "hide",
  "enter-full-screen", "leave-full-screen"];

// The native blur runs in two passes that add about 0.94 px of their own; this asks for `blur` points in total.
const blurSigma = (blur, dpr) => Math.sqrt(Math.max((blur * dpr) ** 2 - 0.89, 0.25)) / 0.96;

/**
 * Puts the glass behind `win` and keeps it there as the window moves, resizes, minimizes and closes.
 * Returns a function that removes it, or null when the glass can't run here (not Windows, no usable GPU).
 */
function attach(win, options = {}) {
  if (!native || win.isDestroyed() || !native.isSupported()) return null;
  const { screen } = require("electron");
  const opts = { ...DEFAULTS, ...options };
  let id = null;
  let shown = false;
  let last = "";
  let square = null;
  let scale = null;
  let detached = false;
  let protectionChanged = false;
  const drop = () => {
    if (id !== null) native.destroyPanel(id);
    id = null;
    shown = false;
    last = "";
    square = null;
    scale = null;
  };
  const detach = () => {
    if (detached) return;
    detached = true;
    for (const event of EVENTS) win.removeListener(event, update);
    win.removeListener("closed", detach);
    screen.removeListener("display-metrics-changed", update);
    drop();
    if (protectionChanged && !win.isDestroyed()) win.setContentProtection(false);
  };
  const update = () => {
    if (detached || win.isDestroyed()) return;
    try {
      // A minimized window reports (-32000, -32000): keep the last good place and just hide.
      if (!win.isVisible() || win.isMinimized()) {
        if (id !== null && shown) native.hidePanel(id, 0);
        shown = false;
        return;
      }
      const bounds = screen.dipToScreenRect(win, win.getContentBounds());
      if (bounds.width <= 0 || bounds.height <= 0) return;
      const dpr = screen.getDisplayMatching(win.getBounds()).scaleFactor;
      // The native lens stores the display scale when its panel is created.
      if (scale !== null && scale !== dpr) drop();
      const nextSquare = win.isMaximized() || win.isFullScreen();
      const params = {
        cornerRadius: nextSquare ? 0 : Math.round(opts.cornerRadius * dpr),
        blurSigma: blurSigma(opts.blur, dpr),
        displacementScale: opts.displacementScale,
        aberrationIntensity: 0,
        saturation: opts.saturation,
      };
      const key = `${bounds.x},${bounds.y},${bounds.width},${bounds.height}`;
      if (id === null) {
        id = native.createPanel({ ...bounds, ...params, dpr, anchorHwnd: win.getNativeWindowHandle(),
          excludeFromCapture: opts.hideFromCapture });
      } else {
        if (key !== last) native.setPanelBounds(id, bounds);
        if (nextSquare !== square) native.setPanelParams(id, params);
      }
      last = key;
      scale = dpr;
      square = nextSquare;
      if (!shown) {
        native.showPanel(id, 0);
        shown = true;
      }
    } catch {
      detach();
    }
  };
  // Hidden from capture, the glass can read the screen with Desktop Duplication, which is cheaper and
  // smoother; the price is that screenshots and screen sharing no longer show the window.
  if (opts.hideFromCapture && !win.isContentProtected()) {
    win.setContentProtection(true);
    protectionChanged = true;
  }
  for (const event of EVENTS) win.on(event, update);
  // A scale change in Settings fires no window event, but the lens needs the new scale.
  screen.on("display-metrics-changed", update);
  win.once("closed", detach);
  update();
  return detached ? null : detach;
}

module.exports = { attach, native, isSupported: () => Boolean(native && native.isSupported()) };
