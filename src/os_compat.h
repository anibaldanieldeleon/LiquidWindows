// Runtime OS compatibility helpers so LiquidWindows loads and degrades cleanly on older Windows 10/11 builds
// instead of failing at DLL load or assuming Windows 11 22H2-only DWM attributes exist.
#pragma once
#include <windows.h>
#include <dwmapi.h>

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace lw {

inline DWORD OsBuildNumber() {
    static const DWORD build = []() -> DWORD {
        struct VersionInfo {
            ULONG size, major, minor, build, platform;
            WCHAR csd[128];
        };
        using RtlGetVersionFn = LONG(WINAPI*)(VersionInfo*);
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
        VersionInfo info{ sizeof(info) };
        if (fn && fn(&info) == 0) return info.build;
        return 0;
    }();
    return build;
}

inline DPI_AWARENESS_CONTEXT SetThreadRealPixels() {
    using Fn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
    static const Fn fn = [] {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<Fn>(GetProcAddress(user32, "SetThreadDpiAwarenessContext")) : nullptr;
    }();
    return fn ? fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) : nullptr;
}

inline void RestoreThreadDpi(DPI_AWARENESS_CONTEXT before) {
    using Fn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
    static const Fn fn = [] {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<Fn>(GetProcAddress(user32, "SetThreadDpiAwarenessContext")) : nullptr;
    }();
    if (fn && before) fn(before);
}

// Real screen pixels, whatever DPI mode the app runs in (no-op before Windows 10 1703).
struct RealPixels {
    DPI_AWARENESS_CONTEXT before = SetThreadRealPixels();
    ~RealPixels() { RestoreThreadDpi(before); }
};

inline UINT WindowDpi(HWND window) {
    using Fn = UINT(WINAPI*)(HWND);
    static const Fn fn = [] {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<Fn>(GetProcAddress(user32, "GetDpiForWindow")) : nullptr;
    }();
    if (fn && window) {
        const UINT dpi = fn(window);
        if (dpi > 0) return dpi;
    }
    const HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}

inline void ToPhysicalPoint(HWND window, POINT* point) {
    using Fn = BOOL(WINAPI*)(HWND, LPPOINT);
    static const Fn fn = [] {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<Fn>(GetProcAddress(user32, "LogicalToPhysicalPointForPerMonitorDPI")) : nullptr;
    }();
    if (fn && window && point) fn(window, point);
}

}  // namespace lw
