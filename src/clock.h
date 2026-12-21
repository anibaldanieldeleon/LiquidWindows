// Time in microseconds, and how long one frame lasts on the monitor a panel is on. Every pacing decision in
// the engine is a fraction of that frame, so the same code holds at 60, 144 or 240 Hz.
#pragma once
#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <cstdint>

namespace lw {

inline int64_t QpcToUs(int64_t ticks) {
    static const int64_t freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    return ticks / freq * 1000000 + ticks % freq * 1000000 / freq;  // no overflow after long uptimes
}

inline int64_t NowUs() {
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return QpcToUs(c.QuadPart);
}

// The first moment after `after` that lies `phaseUs` past one of DWM's vblanks, or 0 when DWM has no timing.
inline int64_t NextVblankPhaseUs(int64_t after, int64_t phaseUs) {
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof(timing);
    if (FAILED(DwmGetCompositionTimingInfo(nullptr, &timing)) || !timing.qpcVBlank || !timing.qpcRefreshPeriod) return 0;
    const int64_t period = QpcToUs(static_cast<int64_t>(timing.qpcRefreshPeriod));
    const int64_t first = QpcToUs(static_cast<int64_t>(timing.qpcVBlank)) + phaseUs;
    return first > after ? first : first + ((after - first) / period + 1) * period;
}

// The monitor's own refresh first: with mixed-rate monitors DWM's single timing is not the panel's monitor.
inline int64_t FrameUsFor(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (monitor && GetMonitorInfoW(monitor, &info) &&
        EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) {
        // 59 Hz in this API is the 59.94 Hz TV timing.
        const double hz = mode.dmDisplayFrequency % 10 == 9 ? (mode.dmDisplayFrequency + 1) / 1.001
                                                            : mode.dmDisplayFrequency;
        return std::clamp<int64_t>(static_cast<int64_t>(1e6 / hz), 2000, 50000);
    }
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof(timing);
    LARGE_INTEGER f{};
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod &&
        QueryPerformanceFrequency(&f)) {
        return std::clamp<int64_t>(static_cast<int64_t>(timing.qpcRefreshPeriod * 1000000 / f.QuadPart), 2000, 50000);
    }
    return 16667;
}

}  // namespace lw
