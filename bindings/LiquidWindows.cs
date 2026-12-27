// LiquidWindows for C# (WPF, WinForms, or anything else that has a window handle). Add this file and liquidwindows.dll to your project.
// Take the DLL of your app's kind: x64, x86 or ARM64. See README.md for how to make each kind of window see-through.
using System;
using System.Runtime.InteropServices;

namespace LiquidWindows
{
    [StructLayout(LayoutKind.Sequential)]
    public struct GlassOptions
    {
        internal uint Size;
        /// <summary>Where the glass goes, in device-independent pixels. Width or Height 0 = to the window's edge.</summary>
        public float X, Y, Width, Height;
        public float CornerRadius, Blur, Bend, Saturation;
        int hideFromCapture, inside;

        /// <summary>Screenshots and screen sharing skip the window. Set before attaching.</summary>
        public bool HideFromCapture { get { return hideFromCapture != 0; } set { hideFromCapture = value ? 1 : 0; } }
        /// <summary>Only for windows whose whole UI is a child window, such as WebView2. Set before attaching.</summary>
        public bool Inside { get { return inside != 0; } set { inside = value ? 1 : 0; } }

        public static GlassOptions Default { get { GlassOptions o; Native.lw_defaults(out o); return o; } }
    }

    /// <summary>A card on your page that is a lens of its own. Lengths as in GlassOptions, from the glass's top left.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct GlassBox
    {
        public float X, Y, Width, Height, CornerRadius;
        /// <summary>The lens is cut to this rectangle, as a scrolled list cuts its rows.</summary>
        public float ClipX, ClipY, ClipWidth, ClipHeight;
        /// <summary>0 to 1: how much a bright backdrop is pulled down, so white text on the card stays readable.</summary>
        public float DimBright;

        public GlassBox(float x, float y, float width, float height, float cornerRadius = 0)
        {
            X = x; Y = y; Width = width; Height = height; CornerRadius = cornerRadius;
            ClipX = ClipY = DimBright = 0; ClipWidth = ClipHeight = 32768;
        }
    }

    /// <summary>Plain: Windows gives no picture of the screen right now (a locked desktop, some remote sessions), so the glass is a plain tint.</summary>
    public enum GlassState { Gone, Live, Plain }

    /// <summary>One piece of glass. It follows its window, and closing the window removes it.</summary>
    public sealed class Glass : IDisposable
    {
        int id;

        public static bool IsSupported { get { return Native.lw_supported() != 0; } }

        /// <param name="window">The window's handle. WPF: new WindowInteropHelper(window).Handle in SourceInitialized or later.</param>
        public Glass(IntPtr window) : this(window, GlassOptions.Default) { }

        public Glass(IntPtr window, GlassOptions options)
        {
            id = Native.lw_attach(window, ref options);
            if (id == 0) throw new InvalidOperationException("LiquidWindows: " + Marshal.PtrToStringAnsi(Native.lw_error()));
        }

        /// <summary>Moves, resizes or restyles the glass. False when it is gone.</summary>
        public bool Update(GlassOptions options) { return Native.lw_update(id, ref options) != 0; }

        /// <summary>Replaces the lenses inside the glass; none removes them. False when the glass is gone.</summary>
        public bool SetBoxes(params GlassBox[] boxes) { return Native.lw_boxes(id, boxes, boxes.Length) != 0; }

        public GlassState State { get { return (GlassState)Native.lw_state(id); } }

        public void Dispose() { Native.lw_detach(id); id = 0; }
    }

    static class Native
    {
        const string Dll = "liquidwindows.dll";
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern int lw_supported();
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern void lw_defaults(out GlassOptions options);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern int lw_attach(IntPtr window, ref GlassOptions options);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern int lw_update(int glass, ref GlassOptions options);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern int lw_boxes(int glass, GlassBox[] boxes, int count);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern int lw_state(int glass);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern void lw_detach(int glass);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr lw_error();
    }
}
