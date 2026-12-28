[![LiquidWindows · Live refraction for Windows apps](assets/cover.jpg)](https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.1.1/LiquidWindows-any-app-60.mp4)

<p align="center">
  <a href="https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.1.1/LiquidWindows-any-app-60.mp4"><strong>Download the 15-second trailer</strong></a>
  &nbsp; · &nbsp; <a href="#try-the-player">Try the player</a>
  &nbsp; · &nbsp; <a href="#install-in-electron">Electron</a>
  &nbsp; · &nbsp; <a href="#any-other-app">Any other app</a>
  &nbsp; · &nbsp; <a href="#screen-capture-and-privacy">Capture &amp; privacy</a>
</p>

# LiquidWindows

LiquidWindows bends the desktop image along the edges of an app's window. Drag it over a line of text or a bright wallpaper and watch the reflection fold back at the rim. Your interface stays sharp and interactive.

There are two ways to use it: an [Electron package](#install-in-electron), and a [plain DLL](#any-other-app) for apps written in C, C++, C#, Python or any language that can call a C function. Both use the same Direct3D 11 and DirectComposition renderer. The glass follows moves, resizing, minimize, restore and close. The default mode keeps the window visible in ordinary screenshots and screen recordings.

**Windows 10 1703+ / Windows 11 (22H2+ for system backdrop check) · x64, x86 for the DLL (ARM64 CI ready) · Direct3D 11 · Node-API 8 · MIT**

## Try the player

![The same Electron player switching from Windows Acrylic to LiquidWindows during a drag](assets/compare.webp)

The clip shows the same player on one Windows 11 desktop. Acrylic follows your Windows settings, so its tint can differ on your machine.

```sh
git clone --branch v1.2.0 https://github.com/anibaldanieldeleon/LiquidWindows.git
cd LiquidWindows
npm ci
npm run example
```

Drag the cover art to move the window. Press **G** to switch between Windows Acrylic and LiquidWindows. Press **Esc** to close. The example includes a short original track and plays locally.

## Install in Electron

In an Electron project, install the tagged release from GitHub.

```sh
npm install github:anibaldanieldeleon/LiquidWindows#v1.2.0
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

`glass.attach(win, options?)` returns an idempotent cleanup function. Call it to remove the glass early. Attach again for more pieces in the same window. Closing the window also cleans up. On unsupported platforms, a missing addon or failure to attach to a visible window, it returns `null`. For a hidden window, panel creation waits until the window is shown.

| Option | Default | Effect |
| --- | ---: | --- |
| `x`, `y`, `width`, `height` | `0` | The part of the page that gets the glass, in device-independent pixels. A width or height of `0` goes to the page's edge. |
| `boxes` | `[]` | Up to 64 lenses inside the glass, such as chat bubbles: `{ x, y, width, height, cornerRadius, clip, dimBright }`, counted from the glass's top left. |
| `cornerRadius` | `8` | Corner radius in device-independent pixels. Goes to zero when glass over the whole window is maximized or fullscreen. |
| `blur` | `1.7` | Softness of the sampled image. The renderer applies a small minimum blur. |
| `displacementScale` | `70` | Strength of the bend near the rim. Set to zero to disable refraction. |
| `saturation` | `1.08` | Color multiplier. Use `1` for neutral color. |
| `hideFromCapture` | `false` | Requests Windows content protection and enables the alternate capture path. |

The cleanup function has two methods. `update(options)` moves, resizes or restyles that piece and keeps what you leave out. `state()` returns `"live"`, `"gone"`, or `"plain"` while Windows gives no picture of the screen and the glass shows a plain tint.

```js
const sidebar = glass.attach(win, { width: 240, cornerRadius: 0 });
sidebar.update({ width: 300, boxes: [{ x: 12, y: 12, width: 276, height: 44, cornerRadius: 12 }] });
```

`glass.isSupported()` loads the native engine and checks GPU initialization. It cannot predict every window or capture restriction. Keep a legible fallback.

## Any other app

Download [LiquidWindows-1.2.0-any-app.zip](https://github.com/anibaldanieldeleon/LiquidWindows/releases/download/v1.2.0/LiquidWindows-1.2.0-any-app.zip) and put `liquidwindows.dll` next to your program. For a 32-bit program, take the one in the `x86` folder. The same files are in this repository. Then attach the glass to your window's handle (`HWND`). The glass follows the window from there, and closing the window removes it.

**C or C++**, with [`liquidwindows.h`](include/liquidwindows.h) and the `liquidwindows.lib` of your kind of program ([64-bit](prebuilds/win32-x64), [32-bit](prebuilds/win32-ia32)):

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

The options are the same in every language, and [`liquidwindows.h`](include/liquidwindows.h) describes each one. `x`, `y`, `width` and `height` place the glass behind part of the window, such as a sidebar. Attach again for more pieces. `bend` is the strength of the edge, where `1` is the default. `lw_boxes` puts lenses of their own inside the glass, such as cards or chat bubbles, and `lw_state` says whether the glass is live. In C# they are `SetBoxes` and `State`, in Python `boxes` and `state`.

Know these limits before you ship it:

- Runtime-compatible with **Windows 10 1703+** and **Windows 11 21H2+** (no static imports of Win10-1703+ DPI helpers or Win11-22H2 `DWMWA_SYSTEMBACKDROP_TYPE`; `hideFromCapture` needs Windows 10 2004 / build 19041 or later). Real-machine testing so far is on Windows 11 x64; a GitHub Actions matrix (`.github/workflows/ci.yml`) is ready to verify `windows-2022` (NT 10.0.20348) and native `windows-11-arm` hardware. The DLL ships for 64-bit and 32-bit programs. `build-dll.cmd arm64` builds `win32-arm64` (`0xaa64`), which is not bundled until the `windows-11-arm` CI run passes.
- Attach only to windows of your own process. Any thread may call, as long as the thread that made the window answers its messages.
- The glass is a second window that moves with yours, so a frame can show the two one step apart. In fresh-boot films at 144 Hz (60 fps capture, Dec 28, 2026), bare window moves measured `0.73 ms` median (`4–6 ms` on the earlier 12-day uptime). Two separate windows (`Af`, matching 1.2.0) were `3–5 of 1,075` frames apart (`0.60 ms` pane-to-app); moving a DirectComposition pane inside a still stage window right after the app's move (`cf`) measured **`0, 2, 5 of 1,075` frames apart** (`0.06 ms` pane-to-app, 10× tighter — next engine candidate). Earlier high-load runs with RustDesk streaming showed `153 of 1,076` (1.2.0) and `159` (1.1.1). Boxes keep their place and color while the window moves; what is behind them bends again 150 ms after the last move.
- With a color key (Tk and WinForms), Windows sends clicks on the empty parts to the window behind. The glass takes them and passes them on to your window. The test does this with sent messages, not with a real mouse.
- Position and size are tested from 100% to 300% display scale by calculation. No scaled screen was tested, only one at 100%.

## Screen capture and privacy

The effect reads pixels behind your window. By default the [Windows Magnification API](src/mag_capture.cc) samples a region around the visible panels, with extra space for dragging. The addon excludes the attached windows from this read. It processes pixels locally in memory and has no recording, file upload or network code.

With `hideFromCapture: true` (`hide_from_capture` in the DLL), LiquidWindows requests content protection for the window, and [Desktop Duplication](src/backdrop.cc) reads every display that such glass touches. A display Windows does not let it duplicate is read with the Magnification API instead. Hidden and normal windows can be open at once; the pieces of glass in one window share the setting. Windows content protection is best effort. Do not rely on it to secure sensitive data.

Fast dragging can briefly reuse an earlier sample. When Windows gives no picture for half a second, as on a locked desktop and in some remote sessions, the glass becomes a plain tint and `state()` says `"plain"`. Protected content of other apps stays blank. Use the system backdrop when desktop sampling is inappropriate.

## Build and verify

The example and tests were checked on Windows 11 x64 with Electron 44.13.3. The checkout was tested with Node.js 26.10.0 and npm 11. Rebuilding also needs Python and Visual Studio Build Tools with the C++ desktop workload and Windows SDK.

```sh
npm ci
npm test
npm run test:windows
npm run build
build-dll.cmd
test\dll.cmd
python test/bindings.py
```

The first test exercises the wrapper with simulated windows. The Windows test opens a temporary Electron window and checks the native renderer. A local Release build takes precedence over the bundled binary. `build-dll.cmd` builds the DLL, and `test\dll.cmd` checks it on real windows. Add `ia32` to either for 32-bit. `test/bindings.py` checks the Python and C# files.

See the [lens shader](src/lens.cc), [window tracking](src/follow.cc), [C interface](src/host.cc) and [example](example/main.js). For problems, [open an issue](https://github.com/anibaldanieldeleon/LiquidWindows/issues) with your Windows build, Electron version or UI kit, display scaling and whether the sample reproduces it. Crop private desktop content from any screenshots.

[MIT license](LICENSE) · Anibal Deleon
