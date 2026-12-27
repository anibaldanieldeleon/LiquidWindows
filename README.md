[![LiquidWindows · Live refraction for Windows apps](assets/cover.jpg)](https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.1.1/LiquidWindows-any-app-60.mp4)

<p align="center">
  <a href="https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.1.1/LiquidWindows-any-app-60.mp4"><strong>Download the 16-second trailer</strong></a>
  &nbsp; · &nbsp; <a href="#try-the-player">Try the player</a>
  &nbsp; · &nbsp; <a href="#install-in-electron">Electron</a>
  &nbsp; · &nbsp; <a href="#any-other-app">Any other app</a>
  &nbsp; · &nbsp; <a href="#screen-capture-and-privacy">Capture &amp; privacy</a>
</p>

# LiquidWindows

LiquidWindows bends the desktop image along the edges of an app's window. Drag it over a line of text or a bright wallpaper and watch the reflection fold back at the rim. Your interface stays sharp and interactive.

There are two ways to use it: an [Electron package](#install-in-electron), and a [plain DLL](#any-other-app) for apps written in C, C++, C#, Python or any language that can call a C function. Both use the same Direct3D 11 and DirectComposition renderer. The glass follows moves, resizing, minimize, restore and close. The default mode keeps the window visible in ordinary screenshots and screen recordings.

**Windows 11 22H2+ · x64 · Direct3D 11 · Node-API 8 · MIT**

## Try the player

![The same Electron player switching from Windows Acrylic to LiquidWindows during a drag](assets/compare.webp)

The clip shows the same player on one Windows 11 desktop. Acrylic follows your Windows settings, so its tint can differ on your machine.

```sh
git clone --branch v1.1.1 https://github.com/anibaldanieldeleon/LiquidWindows.git
cd LiquidWindows
npm ci
npm run example
```

Drag the cover art to move the window. Press **G** to switch between Windows Acrylic and LiquidWindows. Press **Esc** to close. The example includes a short original track and plays locally.

## Install in Electron

In an Electron project, install the tagged release from GitHub.

```sh
npm install github:anibaldanieldeleon/LiquidWindows#v1.1.1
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

<a id="api"></a>

### Electron API

`glass.attach(win, options?)` returns an idempotent cleanup function. Call it to remove the glass early. Closing the window also cleans up. On unsupported platforms, a missing addon or failure to attach to a visible window, it returns `null`. For a hidden window, panel creation waits until the window is shown.

| Option | Default | Effect |
| --- | ---: | --- |
| `cornerRadius` | `8` | Corner radius in device-independent pixels. Goes to zero when maximized or fullscreen. |
| `blur` | `1.7` | Softness of the sampled image. The renderer applies a small minimum blur. |
| `displacementScale` | `70` | Strength of the bend near the rim. Set to zero to disable refraction. |
| `saturation` | `1.08` | Color multiplier. Use `1` for neutral color. |
| `hideFromCapture` | `false` | Requests Windows content protection and enables the alternate capture path. |

`glass.isSupported()` loads the native engine and checks GPU initialization. It cannot predict every window or capture restriction. Attach once per window and keep a legible fallback.

## Any other app

Download [LiquidWindows-1.1.1-any-app.zip](https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.1.1/LiquidWindows-1.1.1-any-app.zip) and put `liquidwindows.dll` next to your program. The same files are in this repository. Then attach the glass to your window's handle (`HWND`). The glass follows the window from there, and closing the window removes it.

**C or C++**, with [`liquidwindows.h`](include/liquidwindows.h) and [`liquidwindows.lib`](prebuilds/win32-x64/liquidwindows.lib):

```c
if (!lw_attach(hwnd, NULL)) puts(lw_error());
```

**C#**, with [`LiquidWindows.cs`](bindings/LiquidWindows.cs) added to your project:

```csharp
var glass = new LiquidWindows.Glass(handle);
```

**Python**, with [`liquidwindows.py`](bindings/liquidwindows.py) next to the DLL:

```python
glass = liquidwindows.attach(hwnd, corner_radius=12)
```

The glass sits right behind your window, so the window has to be see-through where the glass should show:

| UI kit | Make the window see-through | Example |
| --- | --- | --- |
| Win32 | `DwmEnableBlurBehindWindow` with an empty region, then paint black | [C](example/c/main.c) |
| WPF | `WindowStyle=None`, `AllowsTransparency=True`, background `#01000000` | [C#](example/wpf/Program.cs) |
| WinForms | No border, `BackColor` and `TransparencyKey` set to the same dark color | [C#](example/winforms/Program.cs) |
| Qt | `FramelessWindowHint`, `WA_TranslucentBackground`, background painted with alpha 1 | [Python](example/qt/main.py) |
| Tk | `overrideredirect`, `-transparentcolor` set to a dark background color | [Python](example/tk/main.py) |
| WebView2 | `DefaultBackgroundColor = Transparent`, a transparent page, and the `inside` option | |

Other kits should work if they can make a see-through window and give you its handle. These six are the ones that were checked.

The options are the same in every language, and [`liquidwindows.h`](include/liquidwindows.h) describes each one. `x`, `y`, `width` and `height` place the glass behind part of the window, such as a sidebar. Attach again for more pieces. `bend` is the strength of the edge, where `1` is the default.

Know these limits before you ship it:

- It needs a 64-bit process on Windows 11 22H2 or later. There is no ARM64 build yet.
- Attach only to windows of your own process, on the thread that created them.
- The glass is a second window that moves with yours. In a drag test at 60 Hz, 5 of 1,079 frames showed the two one step apart. An app that animates its own window can show more.
- In Tk, clicks on the empty glass go to whatever is behind the window.
- On a screen larger than your main one, glass over a full-size window refreshes only up to the main screen's size, around the middle.
- It was checked at 100% display scale.

## Screen capture and privacy

The effect reads pixels behind your window. By default the [Windows Magnification API](src/mag_capture.cc) samples a region around the visible panels, with extra space for dragging. The addon excludes the attached windows from this read. It processes pixels locally in memory and has no recording, file upload or network code.

With `hideFromCapture: true` (`hide_from_capture` in the DLL), the wrapper requests content protection for the window. When all visible panels use this mode, [Desktop Duplication](src/backdrop.cc) reads the display of the first visible panel. Keep these panels on one monitor. Avoid mixing capture modes. Windows content protection is best effort. Do not rely on it to secure sensitive data.

Fast dragging can briefly reuse an earlier sample. Protected content, locked desktops and some remote sessions may appear blank or stale. Use the system backdrop when desktop sampling is inappropriate.

## Build and verify

The example and tests were checked on Windows 11 x64 with Electron 44.13.3. The checkout was tested with Node.js 26.10.0 and npm 11. Rebuilding also needs Python and Visual Studio Build Tools with the C++ desktop workload and Windows SDK.

```sh
npm ci
npm test
npm run test:windows
npm run build
build-dll.cmd
test\dll.cmd
```

The first test exercises the wrapper with simulated windows. The Windows test opens a temporary Electron window and checks the native renderer. A local Release build takes precedence over the bundled binary. `build-dll.cmd` builds the DLL, and `test\dll.cmd` checks it on real windows.

See the [lens shader](src/lens.cc), [window tracking](src/follow.cc), [C interface](src/host.cc) and [example](example/main.js). For problems, [open an issue](https://github.com/anibaldanieldeleon/LiquidWindows/issues) with your Windows build, Electron version or UI kit, display scaling and whether the sample reproduces it. Crop private desktop content from any screenshots.

[MIT license](LICENSE) · Anibal Deleon
