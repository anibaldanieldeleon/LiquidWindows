"""LiquidWindows for Python (Qt, Tk, or anything else that has a window handle).

    import liquidwindows
    glass = liquidwindows.attach(int(window.winId()), corner_radius=12)

Keep liquidwindows.dll next to this file. The window has to be see-through where the glass should show;
README.md has the setting for each UI kit. Call it on the UI thread, once the window exists.
"""
import ctypes
from pathlib import Path


class _Options(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32)] + [(name, ctypes.c_float) for name in (
        "x", "y", "width", "height", "corner_radius", "blur", "bend", "saturation")] + [
        ("hide_from_capture", ctypes.c_int32), ("inside", ctypes.c_int32)]


def _load():
    here = Path(__file__).resolve().parent
    for path in (here / "liquidwindows.dll", here.parent / "prebuilds" / "win32-x64" / "liquidwindows.dll"):
        if path.exists():
            dll = ctypes.CDLL(str(path))
            dll.lw_defaults.argtypes = [ctypes.POINTER(_Options)]
            dll.lw_defaults.restype = None
            dll.lw_attach.argtypes = [ctypes.c_void_p, ctypes.POINTER(_Options)]
            dll.lw_update.argtypes = [ctypes.c_int32, ctypes.POINTER(_Options)]
            dll.lw_detach.argtypes = [ctypes.c_int32]
            dll.lw_detach.restype = None
            dll.lw_error.restype = ctypes.c_char_p
            return dll
    raise OSError("liquidwindows.dll is not next to " + __file__)


_dll = _load()


def supported():
    """True when the graphics card can draw the glass."""
    return bool(_dll.lw_supported())


class Glass:
    """One piece of glass. It follows its window, and closing the window removes it."""

    def __init__(self, window, **options):
        self._options = _Options()
        _dll.lw_defaults(self._options)
        self._set(options)
        self._id = _dll.lw_attach(window, self._options)
        if not self._id:
            raise RuntimeError("LiquidWindows: " + _dll.lw_error().decode())

    def _set(self, options):
        names = {name for name, _ in _Options._fields_} - {"size"}
        for name, value in options.items():
            if name not in names:
                raise TypeError(f"unknown option {name!r}; use one of {', '.join(sorted(names))}")
            setattr(self._options, name, value)

    def update(self, **options):
        """Moves, resizes or restyles the glass. False when it is gone."""
        self._set(options)
        return bool(_dll.lw_update(self._id, self._options))

    def detach(self):
        _dll.lw_detach(self._id)
        self._id = 0


attach = Glass
