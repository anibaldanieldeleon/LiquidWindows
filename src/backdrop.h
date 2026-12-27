// What is behind the glass: a GPU copy of part of the screen, filled either by Desktop Duplication (windows
// hidden from capture are already left out) or by the Magnification API (chosen windows left out, while the
// rest of the system, remote desktop and screen sharing included, still sees them).
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "mag_capture.h"

namespace lw {

using Microsoft::WRL::ComPtr;

struct Backdrop {
    RECT area{};  // screen pixels the texture holds
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;

    bool Holds(const RECT& r) const;
    // Makes `texture` cover `wanted` (BGRA, sampled by the lens), keeping what it already held of it. False when
    // the device refuses.
    bool Cover(ID3D11Device* device, ID3D11DeviceContext* context, const RECT& wanted);
};

// One monitor through Desktop Duplication. Change-driven: Poll only copies when the desktop changed.
class Duplicator {
public:
    bool open() const { return dup_ != nullptr; }
    HRESULT Open(ID3D11Device* device, HMONITOR monitor);
    const RECT& desktop() const { return desktop_; }  // its place among the screens
    // S_OK: this screen's part of `into` holds a new image. S_FALSE: nothing new. Failure: the duplication is
    // gone (closed here).
    HRESULT Poll(ID3D11DeviceContext* context, Backdrop& into);
    void Close();

private:
    ComPtr<IDXGIOutputDuplication> dup_;
    RECT desktop_{};
    bool fresh_ = false;
};

// Screen rectangles through the magnifier, in tiles where one read cannot hold them, read on a thread of its own: a read waits for DWM, about a frame,
// and the engine has to stay free for window moves meanwhile. The reader also makes the GPU texture, so taking
// a read costs the engine a pointer swap: an upload there made the frame of a mid-drag move late. One read at a time.
class MagnifierReader {
public:
    enum class Result { None, Unchanged, Changed, Failed };
    ~MagnifierReader() { Close(); }
    // A read is running, or finished and not yet taken.
    bool busy() const { return busy_; }
    // Starts a read of `area` with `leaveOut` left out; `wake` is set when it is done. Ignored while busy.
    // `warm`: a size to have a magnifier window ready for afterwards (the drag read while the glass rests).
    void Request(const RECT& area, const std::vector<HWND>& leaveOut, HANDLE wake, ID3D11Device* device,
                 SIZE warm = {});
    // The finished read, if any. Changed: it is in `into` now.
    Result Take(Backdrop& into);
    // Ends the thread and its magnifier, dropping a read in progress. The next Request starts them again.
    void Close();

private:
    void Run();

    MagCapturer capturer_;  // used on the reader thread only; kept across restarts so its fault count holds
    std::thread thread_;
    HANDLE request_ = nullptr;
    std::atomic<bool> busy_{ false };
    std::mutex lock_;  // guards the fields up to `done_`
    bool stop_ = false;
    bool pending_ = false;
    RECT area_{};
    SIZE warm_{};
    std::vector<HWND> leaveOut_;
    HANDLE wake_ = nullptr;
    ComPtr<ID3D11Device> device_;
    bool done_ = false;
    // Written by the reader while busy, read by the engine in Take: the busy flag hands them over.
    bool ok_ = false;
    bool same_ = false;
    RECT readArea_{};
    UINT width_ = 0, height_ = 0;
    ComPtr<ID3D11Texture2D> texture_;  // the read on the GPU; made only when it differs from the last one
    ComPtr<ID3D11ShaderResourceView> view_;
    std::vector<uint8_t> newest_, older_;  // the latest read and the one before, swapped after each read
};

}  // namespace lw
