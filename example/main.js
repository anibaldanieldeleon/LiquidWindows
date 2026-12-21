const path = require("node:path");
const { app, BrowserWindow, nativeTheme } = require("electron");
const glass = require("..");

app.whenReady().then(() => {
  nativeTheme.themeSource = "dark";
  const win = new BrowserWindow({
    width: 492, height: 176, frame: false, resizable: false,
    backgroundColor: "#00000000", backgroundMaterial: "acrylic",
    webPreferences: { sandbox: true, contextIsolation: true, nodeIntegration: false },
  });
  win.loadFile(path.join(__dirname, "index.html"));
  let detach = glass.attach(win, { cornerRadius: 12 });
  if (!detach) console.log("Using Windows Acrylic. LiquidWindows is unavailable.");
  win.webContents.on("before-input-event", (event, key) => {
    if (key.type !== "keyDown" || key.isAutoRepeat || key.control || key.meta || key.alt) return;
    if (key.key === "Escape") win.close();
    if (key.key.toLowerCase() !== "g") return;
    event.preventDefault();
    if (detach) {
      detach();
      detach = null;
    } else {
      detach = glass.attach(win, { cornerRadius: 12 });
    }
    console.log(detach ? "LiquidWindows" : "Windows Acrylic");
  });
});

app.on("window-all-closed", () => app.quit());
app.on("will-quit", () => glass.native?.shutdown());
