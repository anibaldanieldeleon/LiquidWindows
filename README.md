[![LiquidWindows · Live refraction for Electron on Windows](assets/cover.jpg)](https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.0.0/LiquidWindows.mp4)

<p align="center">
  <a href="https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.0.0/LiquidWindows.mp4"><strong>Download the 16-second trailer</strong></a>
  &nbsp; · &nbsp; <a href="#try-the-player">Try the player</a>
  &nbsp; · &nbsp; <a href="#install">Install</a>
  &nbsp; · &nbsp; <a href="#screen-capture-and-privacy">Capture &amp; privacy</a>
</p>

# LiquidWindows

LiquidWindows bends the desktop image along the edges of an Electron window. Drag it over a line of text or a bright wallpaper and watch the reflection fold back at the rim. Your HTML stays sharp and interactive.

The native addon draws inside the window using Direct3D 11 and DirectComposition. It follows moves, resizing, minimize, restore and close. The default mode keeps the window visible in ordinary screenshots and screen recordings.

**Windows 11 22H2+ · x64 · Direct3D 11 · Node-API 8 · MIT**

## Try the player

![The same Electron player switching from Windows Acrylic to LiquidWindows during a drag](assets/compare.webp)

The clip shows the same player on one Windows 11 desktop. Acrylic follows your Windows settings, so its tint can differ on your machine.

```sh
git clone --branch v1.0.0 https://github.com/anibaldanieldeleon/LiquidWindows.git
cd LiquidWindows
npm ci
npm run example
```

Drag the cover art to move the window. Press **G** to switch between Windows Acrylic and LiquidWindows. Press **Esc** to close. The example includes a short original track and plays locally.

## Install

In an Electron project, install the tagged release from GitHub.

```sh
npm install github:anibaldanieldeleon/LiquidWindows#v1.0.0
```

The package includes a Windows x64 binary and TypeScript declarations. Use it in the **main process**, after Electron is ready.

```js
const { app, BrowserWindow } = require("electron");
const glass = require("liquidwindows");

app.whenReady().then(() => {
  const win = new BrowserWindow({
    width: 560,
    height: 360,
    titleBarStyle: "hidden",
    titleBarOverlay: { color: "#00000000", symbolColor: "#ffffff" },
    backgroundColor: "#00000000",
    backgroundMaterial: "acrylic",
  });

  win.loadFile("index.html");
  const detach = glass.attach(win, { cornerRadius: 8 });
  if (!detach) console.log("Using the system backdrop");
});
```

Keep the page background transparent so the glass can show through. Give text a tint or shadow that works over light and dark content.

```css
html, body { background: transparent; }
```

If you package with ASAR, unpack the native `.node` file. A solid page background or a missing binary can hide the effect.

## API

`glass.attach(win, options?)` returns an idempotent cleanup function. Call it to remove the glass early. Closing the window also cleans up. On unsupported platforms, a missing addon or failure to attach to a visible window, it returns `null`. For a hidden window, panel creation waits until the window is shown.

| Option | Default | Effect |
| --- | ---: | --- |
| `cornerRadius` | `8` | Corner radius in device-independent pixels. Goes to zero when maximized or fullscreen. |
| `blur` | `1.7` | Softness of the sampled image. The renderer applies a small minimum blur. |
| `displacementScale` | `70` | Strength of the bend near the rim. Set to zero to disable refraction. |
| `saturation` | `1.08` | Color multiplier. Use `1` for neutral color. |
| `hideFromCapture` | `false` | Requests Windows content protection and enables the alternate capture path. |

`glass.isSupported()` loads the native engine and checks GPU initialization. It cannot predict every window or capture restriction. Attach once per window and keep a legible fallback.

## Screen capture and privacy

The effect reads pixels behind your window. By default the [Windows Magnification API](src/mag_capture.cc) samples a region around the visible panels, with extra space for dragging. The addon excludes the attached windows from this read. It processes pixels locally in memory and has no recording, file upload or network code.

With `hideFromCapture: true`, the wrapper requests content protection for the window. When all visible panels use this mode, [Desktop Duplication](src/backdrop.cc) reads the display of the first visible panel. Keep these panels on one monitor. Avoid mixing capture modes. Windows content protection is best effort. Do not rely on it to secure sensitive data.

Fast dragging can briefly reuse an earlier sample. Protected content, locked desktops and some remote sessions may appear blank or stale. Use the system backdrop when desktop sampling is inappropriate.

## Build and verify

The example and tests were checked on Windows 11 x64 with Electron 44.13.3. The checkout was tested with Node.js 26.10.0 and npm 11. Rebuilding also needs Python and Visual Studio Build Tools with the C++ desktop workload and Windows SDK.

```sh
npm ci
npm test
npm run test:windows
npm run build
```

The first test exercises the wrapper with simulated windows. The Windows test opens a temporary Electron window and checks the native renderer. A local Release build takes precedence over the bundled binary.

See the [lens shader](src/lens.cc), [window tracking](src/follow.cc) and [example](example/main.js). For problems, [open an issue](https://github.com/anibaldanieldeleon/LiquidWindows/issues) with your Windows build, Electron version, display scaling and whether the sample reproduces it. Crop private desktop content from any screenshots.

[MIT license](LICENSE) · Anibal Deleon
