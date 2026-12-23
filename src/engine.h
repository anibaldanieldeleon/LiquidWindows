// The engine: one thread that owns the GPU, the screen capture and every glass panel. JavaScript and the
// window's own thread hand it jobs; it sleeps until a job arrives or the next capture is due.
//
// Each panel is a DirectComposition visual inside its anchor window (beneath the page, which is drawn in
// a child window), so DWM moves the glass with the window. What the engine adds is the picture: when the
// window is about to move, the window's thread asks for the glass at the new place (BeforeMove) and waits
// a little, so the new picture and the new position reach the screen in the same frame.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "backdrop.h"
#include "lens.h"

namespace lw {

using Microsoft::WRL::ComPtr;

// Read by JavaScript as _stats(); the harness takes differences of the counts.
struct Counters {
    std::atomic<int64_t> loopIterations{ 0 }, workUs{ 0 }, renders{ 0 };
    std::atomic<int64_t> magGrabs{ 0 }, magUnchanged{ 0 }, ddaFrames{ 0 };
    std::atomic<int64_t> premoveAsked{ 0 }, premoveOnTime{ 0 }, premoveLate{ 0 };
    std::atomic<int64_t> embedChecks{ 0 }, deviceResets{ 0 };
    std::atomic<int32_t> embedLastError{ 0 }, embeddedPanels{ 0 }, panels{ 0 };
    std::atomic<int64_t> periodUs{ 16667 };
};

struct PanelSpec {
    HWND anchor = nullptr;
    HWND above = nullptr;  // an app window drawn over the glass, left out of the screen reads like the anchor
    RECT bounds{};  // screen pixels
    Look look;
    bool capturable = true;  // the window stays visible to capturers, so the screen is read by the magnifier
};

class Engine {
public:
    static Engine& Get();

    // Any thread. Starts the engine thread once; false (with a reason) when the GPU can't be used.
    bool Start(std::string* error);
    void Stop();
    bool running() const { return running_; }

    // JavaScript's thread. Create waits for the engine; the others only queue a job.
    int Create(const PanelSpec& spec, std::string* error);
    void Destroy(int id);
    void Show(int id, bool shown);
    void Place(int id, const RECT& bounds);
    void Restyle(int id, const Look& look);  // the panel keeps the dpr it was made with
    void Reshape(int id, std::vector<Shape> shapes);

    // The anchor's own thread, from inside WM_WINDOWPOSCHANGING: draw its glass `delta` pixels further on
    // and wait for it, at most three quarters of a frame.
    // `hold` keeps the picture back until ShowHeld, for a caller that waits before it moves the window.
    void BeforeMove(HWND anchor, POINT delta, bool hold = false);
    void ShowHeld(HWND anchor);

    const Counters& counters() const { return counters_; }

private:
    struct Panel {
        HWND anchor = nullptr;
        HWND above = nullptr;
        RECT bounds{};
        Look look;
        std::vector<Shape> shapes;
        bool capturable = true;
        bool shown = false;
        bool dirty = true;
        bool stale = false;  // drawn from an older screen read; redrawn by the next move, or a frame later
        bool boxesOn = false;  // the last draw included the composer and bubble lenses
        bool inTree = false;
        bool held = false;  // drawn, not presented yet
        POINT offset{ LONG_MIN, LONG_MIN };  // inside the anchor's client area, as last committed
        ComPtr<IDCompositionVisual> visual;
        ComPtr<IDXGISwapChain1> chain;
        ComPtr<ID3D11RenderTargetView> target;
        SIZE chainSize{};
        Scratch scratch;
    };
    struct Anchor {
        ComPtr<IDCompositionTarget> target;
        ComPtr<IDCompositionVisual> root;
    };
    enum class Source { None, Magnifier, Duplication };
    using Job = std::function<void()>;

    void Post(Job job);
    bool Call(Job job, DWORD timeoutMs);
    void Run(HANDLE ready, HRESULT* startResult);
    void RunJobs();
    int64_t NextWakeUs() const;

    // Engine thread only from here on.
    HRESULT InitGpu();
    void DropGpu();
    void Recover(int64_t now);
    HRESULT Embed(Panel& panel);
    void Position(Panel& panel);
    void Attach(Panel& panel, bool attach);
    void Render(Panel& panel, bool boxes, bool hold);
    void Tick(int64_t now, bool premove = false, bool hold = false);
    void GrabMagnifier(int64_t now, bool premove);
    void TakeRead(int64_t now);
    void PollDuplication(int64_t now);
    RECT Around(LONG pad) const;
    Panel* Find(int id);
    void Count();

    Counters counters_;
    std::atomic<bool> running_{ false };
    std::atomic<int> shown_{ 0 };
    std::mutex startLock_;
    std::thread thread_;
    HANDLE wake_ = nullptr;
    HANDLE timer_ = nullptr;
    std::mutex jobsLock_;
    std::vector<Job> jobs_;
    int nextId_ = 1;

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIFactory2> factory_;
    ComPtr<IDCompositionDevice> dcomp_;
    Lens lens_;
    bool lost_ = false;
    bool uncommitted_ = false;
    int64_t retryGpuUs_ = 0;

    std::map<int, Panel> panels_;
    std::map<HWND, Anchor> anchors_;

    Source source_ = Source::None;
    Backdrop backdrop_;
    uint64_t backdropVersion_ = 1;
    MagnifierReader reader_;
    Duplicator duplicator_;
    int64_t nextGrabUs_ = 0;
    int64_t lastChangeUs_ = 0;
    int64_t lastMoveUs_ = -1000000000;
    int64_t lastShownUs_ = 0;
    int64_t periodCheckedUs_ = -1000000000;
    int64_t retryDuplicationUs_ = 0;
};

}  // namespace lw
