"""Tk with glass: -transparentcolor turns one color into a hole, and the glass shows through it.

Clicks on the empty glass go to whatever is behind the window; Tk has no nearly clear color to stop that.
"""
import sys
import tkinter as tk
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "bindings"))
import liquidwindows

CLEAR = "#141516"  # dark, so the edges of the text stay clean

root = tk.Tk()
root.title("LiquidWindows in Tk")
root.geometry("440x200+300+300")
root.overrideredirect(True)
root.configure(bg=CLEAR)
root.attributes("-transparentcolor", CLEAR)
tk.Label(root, text="Tk", font=("Segoe UI Semibold", 21), fg="white", bg=CLEAR).place(x=20, y=20)
tk.Button(root, text="A real button", bg="white", relief="flat").place(x=24, y=88, width=140, height=36)
root.bind("<Escape>", lambda event: root.destroy())
root.update_idletasks()
glass = liquidwindows.attach(root.winfo_id(), corner_radius=20)
root.mainloop()
