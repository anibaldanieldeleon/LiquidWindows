#include "mag_capture.h"

#include <magnification.h>

#include <cstring>

namespace {

constexpr wchar_t kHostClass[] = L"LiquidWindowsMagnifierHost";

struct PendingCapture {
    UINT width = 0;
    UINT height = 0;
    uint8_t* pixels = nullptr;  // width * 4 * height bytes, sized before the grab
    bool delivered = false;
};
// MagSetWindowSource calls the callback synchronously on this thread, and the callback has no user data.
thread_local PendingCapture* t_pending = nullptr;
thread_local bool t_faulted = false;

// The callback runs inside a window message sent from the kernel, where no exception may cross back
// (the process dies with 0xC000041D). A fault in our own copy stops here and drops the frame.
bool GuardedCopyRows(uint8_t* dst, const uint8_t* src, size_t row, size_t stride, UINT rows) {
    __try {
        for (UINT y = 0; y < rows; ++y) memcpy(dst + row * y, src + stride * y, row);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                    ? EXCEPTION_EXECUTE_HANDLER
                    : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

BOOL CALLBACK OnImage(HWND, void* src, MAGIMAGEHEADER header, void*, MAGIMAGEHEADER, RECT, RECT, HRGN) {
    PendingCapture* pending = t_pending;
    t_pending = nullptr;  // one image per grab: a later repaint has no buffer to fill
    if (!pending || !src || header.width != pending->width || header.height != pending->height) return TRUE;
    const size_t row = static_cast<size_t>(header.width) * 4;
    const size_t stride = header.stride;
    if (stride < row || header.cbSize < header.offset + stride * (header.height - 1) + row) return TRUE;
    // The header names an RGBA format, but the bytes measure as BGRA: the layout Desktop
    // Duplication gives, so the renderer reads both the same way.
    pending->delivered = GuardedCopyRows(pending->pixels, static_cast<const uint8_t*>(src) + header.offset,
                                         row, stride, header.height);
    if (!pending->delivered) t_faulted = true;
    return TRUE;
}

}  // namespace

bool MagCapturer::Initialize() {
    if (magInitialized_) return true;
    if (faults_ >= kMaxFaults || !MagInitialize()) return false;
    magInitialized_ = true;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);  // fails harmlessly when a previous session registered it
    return true;
}

// Resizing a live magnifier window crashes the process: its WM_SIZE repaint has
// Magnification.dll memcpy past its old buffer (stack: SetWindowPos -> magnifier WM_SIZE ->
// MAGNIFICATION.dll -> msvcrt!memcpy, reproduced by a test window crossing the screen edges). So every
// new size gets a new window, created at that size.
MagCapturer::Window* MagCapturer::Make(int width, int height) {
    for (Window& window : windows_) {
        if (window.magnifier && window.width == width && window.height == height) return &window;
    }
    Window& slot = windows_[1 - last_];
    Destroy(slot);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    // Never shown: the magnifier draws for the callback, not for the screen.
    slot.host = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kHostClass, L"", WS_POPUP,
                                0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (slot.host) {
        SetLayeredWindowAttributes(slot.host, 0, 255, LWA_ALPHA);
        slot.magnifier = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, width, height, slot.host,
                                         nullptr, instance, nullptr);
    }
    if (!slot.magnifier || !MagSetImageScalingCallback(slot.magnifier, OnImage)) {
        Destroy(slot);
        return nullptr;
    }
    slot.width = width;
    slot.height = height;
    return &slot;
}

void MagCapturer::Destroy(Window& window) {
    if (window.host) DestroyWindow(window.host);  // also destroys the magnifier child
    window = Window{};
}

void MagCapturer::DestroyWindows() {
    for (Window& window : windows_) Destroy(window);
}

void MagCapturer::Prepare(int width, int height) {
    if (magInitialized_ && !t_faulted && width > 0 && height > 0) Make(width, height);
}

void MagCapturer::Shutdown() {
    if (t_faulted) ++faults_;
    t_faulted = false;
    DestroyWindows();
    if (magInitialized_) MagUninitialize();
    magInitialized_ = false;
}

bool MagCapturer::faulted() const {
    return t_faulted;
}

bool MagCapturer::Capture(const RECT& rect, const std::vector<HWND>& exclude, const Sink& sink) {
    if (!magInitialized_ || t_faulted) return false;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return false;
    Window* window = Make(width, height);
    if (!window) return false;
    last_ = static_cast<int>(window - windows_);
    if (exclude != window->filter) {
        std::vector<HWND> list = exclude;
        if (!MagSetWindowFilterList(window->magnifier, MW_FILTERMODE_EXCLUDE, static_cast<int>(list.size()),
                                    list.data())) {
            return false;
        }
        window->filter = exclude;
    }
    const UINT row = static_cast<UINT>(width) * 4;
    pixels_.resize(static_cast<size_t>(row) * height);  // never inside the callback: no allocation there
    PendingCapture pending{ static_cast<UINT>(width), static_cast<UINT>(height), pixels_.data(), false };
    t_pending = &pending;
    const BOOL ok = MagSetWindowSource(window->magnifier, rect);
    t_pending = nullptr;
    if (!ok || !pending.delivered || t_faulted) return false;
    sink(pixels_.data(), row, static_cast<UINT>(width), static_cast<UINT>(height));
    return true;
}
