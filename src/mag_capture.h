// Magnification API capturer: reads the screen with chosen windows left out, without hiding those
// windows from anyone else. Screen sharing keeps seeing the window and its glass, and the glass never refracts
// itself. Desktop Duplication can only leave out WDA_EXCLUDEFROMCAPTURE windows, which every capturer
// skips. Each frame is a CPU copy, so the session uses this only while a panel asks to stay capturable.
// Worker thread only: the magnifier window belongs to the thread that made it.
#pragma once
#include <windows.h>

#include <cstdint>
#include <functional>
#include <vector>

class MagCapturer {
public:
    using Sink = std::function<void(const uint8_t* bgra, UINT stride, UINT width, UINT height)>;

    ~MagCapturer() { Shutdown(); }
    // False after kMaxFaults memory faults in this process: the session stops using the magnifier.
    bool Initialize();
    void Shutdown();
    bool initialized() const { return magInitialized_; }
    // Our copy of a magnifier image faulted since Initialize. The caller shuts down and retries.
    bool faulted() const;
    // Captures `rect` (virtual-desktop physical pixels) with `exclude` left out; `sink` gets the BGRA
    // rows after the magnifier returns, from a copy this class owns. False when Windows gave no image.
    // A new size gets a new magnifier window instead of resizing one (see Make).
    bool Capture(const RECT& rect, const std::vector<HWND>& exclude, const Sink& sink);
    // Makes the window for a `width` x `height` capture ahead of time, keeping the one used last.
    void Prepare(int width, int height);

private:
    static constexpr int kMaxFaults = 3;
    struct Window {
        HWND host = nullptr;
        HWND magnifier = nullptr;
        int width = 0, height = 0;
        std::vector<HWND> filter;
    };
    // The window for this size, made in the slot not used last if there is none.
    Window* Make(int width, int height);
    static void Destroy(Window& window);
    void DestroyWindows();

    // Two sizes, so a drag (wide read) and a rest (narrow read) never rebuild each other's window: making
    // one mid-drag cost a frame.
    Window windows_[2];
    int last_ = 0;
    bool magInitialized_ = false;
    int faults_ = 0;
    std::vector<uint8_t> pixels_;
};
