"""LiquidWindows for Python (Qt, Tk, or anything else that has a window handle).

    import liquidwindows
    glass = liquidwindows.attach(int(window.winId()), corner_radius=12)

Keep liquidwindows.dll next to this file. The window has to be see-through where the glass should show;
README.md has the setting for each UI kit. Call it on the UI thread, once the window exists.
"""
import ctypes
import sysconfig
from pathlib import Path


class _Options(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32)] + [(name, ctypes.c_float) for name in (
        "x", "y", "width", "height", "corner_radius", "blur", "bend", "saturation")] + [
        ("hide_from_capture", ctypes.c_int32), ("inside", ctypes.c_int32)]


class _Box(ctypes.Structure):
    _fields_ = [(name, ctypes.c_float) for name in (
        "x", "y", "width", "height", "corner_radius", "clip_x", "clip_y", "clip_width", "clip_height", "dim_bright")]


def _load():
    here = Path(__file__).resolve().parent
    kind = "ia32" if ctypes.sizeof(ctypes.c_void_p) == 4 else "arm64" if sysconfig.get_platform().lower() == "win-arm64" else "x64"
    for path in (here / "liquidwindows.dll", here.parent / "prebuilds" / f"win32-{kind}" / "liquidwindows.dll"):
        if path.exists():
            dll = ctypes.CDLL(str(path))
            dll.lw_defaults.argtypes = [ctypes.POINTER(_Options)]
            dll.lw_defaults.restype = None
            dll.lw_attach.argtypes = [ctypes.c_void_p, ctypes.POINTER(_Options)]
            dll.lw_update.argtypes = [ctypes.c_int32, ctypes.POINTER(_Options)]
            dll.lw_boxes.argtypes = [ctypes.c_int32, ctypes.POINTER(_Box), ctypes.c_int32]
            dll.lw_state.argtypes = [ctypes.c_int32]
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

    def boxes(self, *boxes):
        """Replaces the lenses inside the glass. Each is a dict: x, y, width, height, and if you like corner_radius,
        dim_bright and clip=(x, y, width, height). No boxes removes them. False when the glass is gone."""
        rows = (_Box * len(boxes))()
        for row, box in zip(rows, boxes):
            box = dict(box)
            clip = box.pop("clip", (0, 0, 32768, 32768))
            row.clip_x, row.clip_y, row.clip_width, row.clip_height = clip
            for name, value in box.items():
                if name not in ("x", "y", "width", "height", "corner_radius", "dim_bright"):
                    raise TypeError(f"unknown box option {name!r}")
                setattr(row, name, value)
        return bool(_dll.lw_boxes(self._id, rows, len(boxes)))

    @property
    def state(self):
        """"live", "plain" (Windows gives no picture of the screen right now, so it is a plain tint) or "gone"."""
        return ("gone", "live", "plain")[_dll.lw_state(self._id)]

    def detach(self):
        _dll.lw_detach(self._id)
        self._id = 0


attach = Glass
