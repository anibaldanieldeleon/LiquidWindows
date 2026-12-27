"""Checks bindings/liquidwindows.py in Tk, and bindings/LiquidWindows.cs in 64-bit and 32-bit WinForms programs.

Needs the DLLs in prebuilds. Run: python test/bindings.py. Small windows open for a moment.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import tkinter as tk
from pathlib import Path

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo / "bindings"))
import liquidwindows

root = tk.Tk()
root.geometry("200x100+60+60")
root.overrideredirect(True)
root.configure(bg="#141516")
root.attributes("-transparentcolor", "#141516")
root.update()
glass = liquidwindows.attach(root.winfo_id(), corner_radius=20)
assert glass.state == "live"
assert glass.update(width=120) and glass.boxes({"x": 10, "y": 10, "width": 80, "height": 30, "corner_radius": 8}) and glass.boxes()
for wrong in (lambda: glass.update(colour=1), lambda: glass.boxes({"wide": 1})):
    try:
        wrong()
    except TypeError:
        continue
    raise AssertionError("a wrong name must raise TypeError")
glass.detach()
assert glass.state == "gone" and not glass.update(width=100) and not glass.boxes()
root.destroy()
print("PASS Python binding")

PROGRAM = """
using System; using System.Drawing; using System.Windows.Forms; using LiquidWindows;
static class Check {
    static void That(bool ok, string what) { if (!ok) { Console.WriteLine("FAIL " + what); Environment.Exit(1); } }
    [STAThread] static void Main() {
        var form = new Form { FormBorderStyle = FormBorderStyle.None, StartPosition = FormStartPosition.Manual, ShowInTaskbar = false,
                              Location = new Point(60, 60), Size = new Size(200, 100), BackColor = Color.FromArgb(20, 21, 22) };
        form.TransparencyKey = form.BackColor;
        form.Show(); Application.DoEvents();
        var options = GlassOptions.Default;
        That(options.Bend == 1 && options.CornerRadius == 8 && !options.HideFromCapture && !options.Inside, "defaults");
        options.HideFromCapture = true;
        var glass = new Glass(form.Handle, options);
        That(glass.State == GlassState.Live, "live");
        options.Width = 120;
        That(glass.Update(options) && glass.SetBoxes(new GlassBox(10, 10, 80, 30, 8)) && glass.SetBoxes(), "update and boxes");
        options.Blur = float.NaN;
        That(!glass.Update(options), "a blur that is no number");
        glass.Dispose();
        That(glass.State == GlassState.Gone && !glass.SetBoxes(), "gone");
        try { new Glass(IntPtr.Zero); That(false, "no window"); } catch (InvalidOperationException) { }
        Console.WriteLine("PASS C# binding, " + IntPtr.Size * 8 + "-bit");
    }
}
"""
csc = Path(os.environ["WINDIR"], "Microsoft.NET/Framework64/v4.0.30319/csc.exe")
for kind, platform in ("x64", "x64"), ("ia32", "x86"):
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "check.cs").write_text(PROGRAM, encoding="utf-8")
        shutil.copy(repo / f"prebuilds/win32-{kind}/liquidwindows.dll", folder)
        subprocess.run([csc, "/nologo", f"/platform:{platform}", "/out:check.exe", "check.cs", repo / "bindings/LiquidWindows.cs"], cwd=folder, check=True)
        subprocess.run([Path(folder, "check.exe")], check=True)
