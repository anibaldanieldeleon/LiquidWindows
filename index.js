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
const DEFAULTS = { x: 0, y: 0, width: 0, height: 0, cornerRadius: 8, blur: 1.7, displacementScale: 70, saturation: 1.08,
  boxes: [], hideFromCapture: false };
const RECT = ["x", "y", "width", "height"];
const EVENTS = ["move", "resize", "maximize", "unmaximize", "minimize", "restore", "show", "hide",
  "enter-full-screen", "leave-full-screen"];

// The native blur runs in two passes that add about 0.94 px of their own; this asks for `blur` points in total.
const blurSigma = (blur, dpr) => Math.sqrt(Math.max((blur * dpr) ** 2 - 0.89, 0.25)) / 0.96;

// `options` over `before`; one that is undefined counts as left out.
function merged(before, options) {
  options = { ...before, ...Object.fromEntries(Object.entries(options).filter(([, value]) => value !== undefined)) };
  const numbers = RECT.map(name => [name, options[name]]);
  if (!Array.isArray(options.boxes) || options.boxes.length > 64) throw new TypeError("boxes must be a list of at most 64");
  for (const box of options.boxes) {
    for (const name of RECT) numbers.push([`box ${name}`, box[name]]);
    numbers.push(["box cornerRadius", box.cornerRadius ?? 0], ["box dimBright", box.dimBright ?? 0]);
    if (box.clip) for (const name of RECT) numbers.push([`box clip ${name}`, box.clip[name]]);
  }
  for (const [name, n] of numbers) if (!Number.isFinite(n)) throw new TypeError(`${name} must be a number`);
  return options;
}

// The piece of the window's content that gets the glass, in screen pixels, or null when none of it is inside the window.
// Each edge is rounded by itself, so two pieces that touch on the page touch on the screen at 125% too.
function pieceOn(content, dpr, { x, y, width, height }) {
  const right = content.x + content.width, bottom = content.y + content.height;
  const px = dips => Math.round(dips * dpr);
  const left = Math.max(content.x, content.x + px(x)), top = Math.max(content.y, content.y + px(y));
  const piece = { x: left, y: top, width: (width > 0 ? Math.min(right, content.x + px(x + width)) : right) - left,
    height: (height > 0 ? Math.min(bottom, content.y + px(y + height)) : bottom) - top };
  return piece.width > 0 && piece.height > 0 ? piece : null;
}

// What the addon takes: 10 numbers a box, in the piece's own pixels.
const shapes = (boxes, dpr) => boxes.flatMap(({ x, y, width, height, cornerRadius = 0, dimBright = 0, clip }) => [
  ...[x, y, width, height, cornerRadius].map(n => n * dpr),
  ...(clip ? [clip.x, clip.y, clip.x + clip.width, clip.y + clip.height].map(n => n * dpr) : [0, 0, 1e5, 1e5]), dimBright]);

// Several pieces in one window share its content protection: the last one that asked for it puts it back.
const protection = new WeakMap();
function protect(win) {
  const held = protection.get(win) ?? { pieces: 0, before: win.isContentProtected() };
  if (held.pieces++ === 0 && !held.before) win.setContentProtection(true);
  protection.set(win, held);
}
function unprotect(win) {
  const held = protection.get(win);
  if (--held.pieces > 0) return;
  protection.delete(win);
  if (!held.before && !win.isDestroyed()) win.setContentProtection(false);
}

/**
 * Puts the glass behind `win`, or behind a part of it, and keeps it there as the window moves, resizes, minimizes
 * and closes. Attach again for more pieces. Returns a function that removes this piece, with `update(options)` to
 * move, resize or restyle it and `state()`, or null when the glass can't run here (not Windows, no usable GPU).
 */
function attach(win, options = {}) {
  let opts = merged(DEFAULTS, options);
  if (!native || win.isDestroyed() || !native.isSupported()) return null;
  const { screen } = require("electron");
  let id = null;
  let shown = false;
  let last = "";
  let look = "";
  let scale = null;
  let reshape = true;
  let detached = false;
  const drop = () => {
    if (id !== null) native.destroyPanel(id);
    id = null;
    shown = false;
    last = "";
    look = "";
    scale = null;
    reshape = true;
  };
  const detach = () => {
    if (detached) return;
    detached = true;
    for (const event of EVENTS) win.removeListener(event, update);
    win.removeListener("closed", detach);
    screen.removeListener("display-metrics-changed", update);
    drop();
    if (opts.hideFromCapture) unprotect(win);
  };
  const update = () => {
    if (detached || win.isDestroyed()) return;
    try {
      const hide = () => {
        if (id !== null && shown) native.hidePanel(id, 0);
        shown = false;
      };
      // A minimized window reports (-32000, -32000): keep the last good place and just hide.
      if (!win.isVisible() || win.isMinimized()) return hide();
      const content = screen.dipToScreenRect(win, win.getContentBounds());
      if (content.width <= 0 || content.height <= 0) return;
      const dpr = screen.getDisplayMatching(win.getBounds()).scaleFactor;
      const bounds = pieceOn(content, dpr, opts);
      if (!bounds) return hide();
      // The native lens stores the display scale when its panel is created.
      if (scale !== null && scale !== dpr) drop();
      const whole = RECT.every(side => bounds[side] === content[side]);
      const params = {
        cornerRadius: whole && (win.isMaximized() || win.isFullScreen()) ? 0 : Math.round(opts.cornerRadius * dpr),
        blurSigma: blurSigma(opts.blur, dpr),
        displacementScale: opts.displacementScale,
        aberrationIntensity: 0,
        saturation: opts.saturation,
      };
      const key = `${bounds.x},${bounds.y},${bounds.width},${bounds.height}`, nextLook = JSON.stringify(params);
      if (id === null) {
        id = native.createPanel({ ...bounds, ...params, dpr, anchorHwnd: win.getNativeWindowHandle(),
          excludeFromCapture: opts.hideFromCapture });
      } else {
        if (key !== last) native.setPanelBounds(id, bounds);
        if (nextLook !== look) native.setPanelParams(id, params);
      }
      if (reshape && (opts.boxes.length || last)) native.setPanelShapes(id, shapes(opts.boxes, dpr));
      last = key;
      look = nextLook;
      scale = dpr;
      reshape = false;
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
  if (opts.hideFromCapture) protect(win);
  for (const event of EVENTS) win.on(event, update);
  // A scale change in Settings fires no window event, but the lens needs the new scale.
  screen.on("display-metrics-changed", update);
  win.once("closed", detach);
  update();
  if (detached) return null;
  detach.update = changes => {
    if (detached) return false;
    opts = merged(opts, { ...changes, hideFromCapture: undefined });
    reshape ||= Boolean(changes.boxes);
    update();
    return !detached;
  };
  detach.state = () => detached ? "gone" : id !== null && native.isPlain(id) ? "plain" : "live";
  return detach;
}

module.exports = { attach, native, isSupported: () => Boolean(native && native.isSupported()) };
