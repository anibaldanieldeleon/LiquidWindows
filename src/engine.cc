#include "engine.h"

#include <algorithm>
#include <climits>
#include <memory>

#include "clock.h"

namespace lw {
namespace {

constexpr LONG kMarginPx = 48;               // extra screen read around the still glass, so small moves need no new read
// While dragging: a read that lands mid-drag knocks the glass out of step with the window for a frame or
// two (measured: 18% of fast-drag frames with reads every 24 px, 9% with every 150 px), so drags read wide.
constexpr LONG kDragMarginPx = 300;
constexpr LONG kAheadPx = 32;  // during a drag, read again once the glass is this close to the edge of what was read
constexpr int64_t kMoveHoldUs = 150000;      // a window moved this recently is still being dragged
constexpr int64_t kSettleUs = 1000000;       // the screen behind unchanged this long: slow the reads down
constexpr int64_t kMagnifierIdleUs = 66667;  // magnifier reads while nothing changes (15 per second)
constexpr int64_t kReleaseUs = 3000000;      // no glass shown this long: let go of the capture
constexpr int64_t kRetryUs = 250000;
constexpr int64_t kPremoveCapUs = 5000;
// Magnifier reads land this far into the frame after a vblank. Measured on a test machine (still-window test, 3 rounds,
// 60 Hz): 9 ms of 16.7 cut the median lag from 41.5 ms (unaligned) to 31 ms.
constexpr double kReadPhase = 0.54;

bool DeviceGone(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
}

// A wait that still answers messages other threads send to this one. createPanel runs on the window's own
// thread, and embedding the glass may need that window to answer.
bool WaitAnswering(HANDLE event, DWORD timeoutMs) {
    const ULONGLONG until = GetTickCount64() + timeoutMs;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const DWORD left = now >= until ? 0 : static_cast<DWORD>(until - now);
        const DWORD r = MsgWaitForMultipleObjectsEx(1, &event, left, QS_SENDMESSAGE, 0);
        if (r == WAIT_OBJECT_0) return true;
        if (r != WAIT_OBJECT_0 + 1) return false;
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

std::shared_ptr<void> NewEvent() {
    return std::shared_ptr<void>(CreateEventW(nullptr, TRUE, FALSE, nullptr), [](HANDLE h) {
        if (h) CloseHandle(h);
    });
}

RECT VirtualScreen() {
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return { x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
}

}  // namespace

Engine& Engine::Get() {
    static Engine* engine = new Engine();  // never destroyed: its thread may outlive static destruction at exit
    return *engine;
}

bool Engine::Start(std::string* error) {
    std::lock_guard<std::mutex> lock(startLock_);
    if (running_) return true;
    if (thread_.joinable()) thread_.join();
    if (!wake_) wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!timer_) timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);  // before Windows 10 1803
    if (!wake_ || !timer_) {
        *error = "no event or timer";
        return false;
    }
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT result = E_FAIL;
    running_ = true;
    thread_ = std::thread(&Engine::Run, this, ready, &result);
    WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    if (FAILED(result)) {
        thread_.join();
        char text[64];
        snprintf(text, sizeof(text), "GPU setup failed (0x%08lX)", static_cast<unsigned long>(result));
        *error = text;
        return false;
    }
    return true;
}

void Engine::Stop() {
    std::lock_guard<std::mutex> lock(startLock_);
    if (!thread_.joinable()) return;
    Post([this] { running_ = false; });
    thread_.join();
}

void Engine::Post(Job job) {
    {
        std::lock_guard<std::mutex> lock(jobsLock_);
        jobs_.push_back(std::move(job));
    }
    SetEvent(wake_);
}

bool Engine::Call(Job job, DWORD timeoutMs) {
    auto done = NewEvent();
    if (!done.get()) return false;
    Post([job = std::move(job), done] {
        job();
        SetEvent(done.get());
    });
    return WaitAnswering(done.get(), timeoutMs);
}

void Engine::RunJobs() {
    std::vector<Job> jobs;
    {
        std::lock_guard<std::mutex> lock(jobsLock_);
        jobs.swap(jobs_);
    }
    for (Job& job : jobs) job();
}

// ---- JavaScript's side ----

int Engine::Create(const PanelSpec& spec, std::string* error) {
    if (!Start(error)) return 0;
    struct Result {
        int id = 0;
        HRESULT hr = E_PENDING;
    };
    auto result = std::make_shared<Result>();
    const bool answered = Call([this, spec, result] {
        Panel panel;
        panel.anchor = spec.anchor;
        panel.above = spec.above;
        panel.bounds = spec.bounds;
        panel.look = spec.look;
        panel.capturable = spec.capturable;
        result->hr = Embed(panel);
        if (FAILED(result->hr)) return;
        result->id = nextId_++;
        panels_.emplace(result->id, std::move(panel));
        Count();
    }, 3000);
    if (!answered) {
        *error = "the glass engine did not answer";
        return 0;
    }
    if (!result->id) {
        char text[64];
        snprintf(text, sizeof(text), "embedding the glass failed (0x%08lX)", static_cast<unsigned long>(result->hr));
        *error = text;
    }
    return result->id;
}

void Engine::Destroy(int id) {
    if (!running_) return;
    Post([this, id] {
        auto it = panels_.find(id);
        if (it == panels_.end()) return;
        if (it->second.shown) --shown_;
        Attach(it->second, false);
        const HWND anchor = it->second.anchor;
        panels_.erase(it);
        const bool anchorUsed = std::any_of(panels_.begin(), panels_.end(),
                                            [anchor](const auto& entry) { return entry.second.anchor == anchor; });
        if (!anchorUsed) {
            if (dcomp_) dcomp_->Commit();  // the visual leaves before its target does
            uncommitted_ = false;
            anchors_.erase(anchor);
        }
        Count();
    });
}

void Engine::Show(int id, bool shown) {
    if (!running_) return;
    Post([this, id, shown] {
        Panel* panel = Find(id);
        if (!panel || panel->shown == shown) return;
        panel->shown = shown;
        shown_ += shown ? 1 : -1;
        if (!shown) {
            Attach(*panel, false);
            return;
        }
        if (FAILED(Embed(*panel))) return;
        Position(*panel);
        panel->dirty = true;
        Tick(NowUs());  // draws from what was read, and asks for a read if that does not cover the panel
        Attach(*panel, true);
    });
}

void Engine::Place(int id, const RECT& bounds) {
    if (!running_) return;
    Post([this, id, bounds] {
        Panel* panel = Find(id);
        if (!panel || EqualRect(&panel->bounds, &bounds)) return;  // BeforeMove already drew it here
        const bool resized = bounds.right - bounds.left != panel->bounds.right - panel->bounds.left ||
                             bounds.bottom - bounds.top != panel->bounds.bottom - panel->bounds.top;
        if (!resized) lastMoveUs_ = NowUs();
        panel->bounds = bounds;
        panel->dirty = true;
        if (!panel->shown || FAILED(Embed(*panel))) return;
        Tick(NowUs());
        Position(*panel);
    });
}

void Engine::Restyle(int id, const Look& look) {
    if (!running_) return;
    Post([this, id, look] {
        Panel* panel = Find(id);
        if (!panel) return;
        const float dpr = panel->look.dpr;
        panel->look = look;
        panel->look.dpr = dpr;
        panel->dirty = true;
    });
}

static bool ShapesEqual(const std::vector<Shape>& a, const std::vector<Shape>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const Shape& x = a[i];
        const Shape& y = b[i];
        if (x.x != y.x || x.y != y.y || x.width != y.width || x.height != y.height ||
            x.radius != y.radius || x.clipLeft != y.clipLeft || x.clipTop != y.clipTop ||
            x.clipRight != y.clipRight || x.clipBottom != y.clipBottom || x.dimBright != y.dimBright) {
            return false;
        }
    }
    return true;
}

void Engine::Reshape(int id, std::vector<Shape> shapes) {
    if (!running_) return;
    // Non-blocking shape update: RunJobs() executes before Tick(NowUs()) + dcomp_->Commit() on the engine
    // thread, so scrolling updates shapes and caches blur without stalling Node/Renderer IPC.
    Post([this, id, shapes = std::move(shapes)]() mutable {
        Panel* panel = Find(id);
        if (!panel || ShapesEqual(panel->shapes, shapes)) return;
        panel->shapes = std::move(shapes);
        panel->dirty = true;
    });
}

void Engine::BeforeMove(HWND anchor, POINT delta, bool hold) {
    if (!running_ || shown_ <= 0) return;
    ++counters_.premoveAsked;
    auto done = NewEvent();
    if (!done.get()) return;
    // Most of a frame, never more: past that, the window would rather move late than stall the drag.
    const int64_t budgetUs = std::min(kPremoveCapUs, counters_.periodUs.load() * 3 / 4);
    Post([this, anchor, delta, hold, done] {
        lastMoveUs_ = NowUs();
        bool any = false;
        for (auto& [id, panel] : panels_) {
            if (panel.anchor != anchor) continue;
            OffsetRect(&panel.bounds, delta.x, delta.y);
            panel.dirty = true;
            any = any || panel.shown;
        }
        if (any) Tick(lastMoveUs_, true, hold);
        SetEvent(done.get());
    });
    const DWORD waitMs = static_cast<DWORD>(std::max<int64_t>(1, budgetUs / 1000));
    if (WaitForSingleObject(done.get(), waitMs) == WAIT_OBJECT_0) {
        ++counters_.premoveOnTime;
    } else {
        ++counters_.premoveLate;
    }
}

void Engine::ShowHeld(HWND anchor) {
    if (!running_ || shown_ <= 0) return;
    Post([this, anchor] {
        for (auto& [id, panel] : panels_) {
            if (panel.anchor != anchor || !panel.held || !panel.chain) continue;
            panel.held = false;
            if (DeviceGone(panel.chain->Present(0, 0))) lost_ = true;
        }
    });
}

// ---- The engine thread ----

void Engine::Run(HANDLE ready, HRESULT* startResult) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // real pixels in any app
    HRESULT hr = InitGpu();
    *startResult = hr;
    if (FAILED(hr)) running_ = false;
    SetEvent(ready);  // startResult and ready belong to Start's frame: not touched after this
    if (FAILED(hr)) return;

    while (running_) {
        const int64_t wakeUs = NextWakeUs();
        if (wakeUs == INT64_MAX) {
            CancelWaitableTimer(timer_);
        } else {
            LARGE_INTEGER due;
            due.QuadPart = -std::max<int64_t>(1, (wakeUs - NowUs()) * 10);  // relative, in 100 ns
            SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE);
        }
        HANDLE handles[] = { wake_, timer_ };
        MsgWaitForMultipleObjectsEx(2, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

        const int64_t start = NowUs();
        ++counters_.loopIterations;
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {  // the magnifier's windows live on this thread
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        RunJobs();
        if (lost_ && start >= retryGpuUs_) Recover(start);
        Tick(NowUs());
        if (uncommitted_ && dcomp_) {
            dcomp_->Commit();
            uncommitted_ = false;
        }
        counters_.workUs += NowUs() - start;
    }

    panels_.clear();
    anchors_.clear();
    shown_ = 0;
    Count();
    DropGpu();
}

int64_t Engine::NextWakeUs() const {
    if (lost_) return retryGpuUs_;
    if (shown_ > 0) {
        int64_t wake = source_ == Source::Magnifier && reader_.busy() ? INT64_MAX : nextGrabUs_;  // the read wakes us
        for (const auto& [id, panel] : panels_) {
            if (panel.shown && panel.stale) wake = std::min(wake, lastMoveUs_ + counters_.periodUs.load());
        }
        return wake;
    }
    if (source_ != Source::None) return lastShownUs_ + kReleaseUs;
    return INT64_MAX;
}

HRESULT Engine::InitGpu() {
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &device_, nullptr, &context_);
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(hr)) hr = device_.As(&dxgi);
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory_));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&dcomp_));
    if (SUCCEEDED(hr)) hr = lens_.Init(device_.Get());
    if (FAILED(hr)) DropGpu();
    return hr;
}

// Lets go of everything on the GPU and the capture. The panels keep their place and look, so Recover can
// rebuild them.
void Engine::DropGpu() {
    for (auto& [id, panel] : panels_) {
        panel.inTree = false;
        panel.offset = { LONG_MIN, LONG_MIN };
        panel.visual.Reset();
        panel.target.Reset();
        panel.chain.Reset();
        panel.chainSize = {};
        panel.scratch = Scratch{};
        panel.dirty = true;
    }
    anchors_.clear();
    backdrop_ = Backdrop{};
    ++backdropVersion_;
    reader_.Close();
    duplicator_.Close();
    source_ = Source::None;
    lens_ = Lens{};
    dcomp_.Reset();
    factory_.Reset();
    if (context_) context_->ClearState();
    context_.Reset();
    device_.Reset();
    uncommitted_ = false;
    Count();
}

// The GPU was reset (a driver update or crash): build everything again and put the shown glass back.
void Engine::Recover(int64_t now) {
    ++counters_.deviceResets;
    DropGpu();
    if (FAILED(InitGpu())) {
        retryGpuUs_ = now + 1000000;
        return;
    }
    lost_ = false;
    nextGrabUs_ = 0;
    for (auto& [id, panel] : panels_) {
        if (!panel.shown || FAILED(Embed(panel))) continue;
        Position(panel);
    }
    Tick(NowUs());
    for (auto& [id, panel] : panels_) {
        if (panel.shown && panel.visual) Attach(panel, true);
    }
}

// Makes sure the panel has its place under the anchor and a picture the size of its bounds.
HRESULT Engine::Embed(Panel& panel) {
    if (!dcomp_) return E_UNEXPECTED;
    HRESULT hr = S_OK;
    auto found = anchors_.find(panel.anchor);
    if (found == anchors_.end()) {
        ++counters_.embedChecks;
        Anchor anchor;
        // topmost FALSE: under the window's child windows, where Chromium draws the page.
        hr = dcomp_->CreateTargetForHwnd(panel.anchor, FALSE, &anchor.target);
        if (SUCCEEDED(hr)) hr = dcomp_->CreateVisual(&anchor.root);
        if (SUCCEEDED(hr)) hr = anchor.target->SetRoot(anchor.root.Get());
        if (FAILED(hr)) {
            counters_.embedLastError = hr;
            return hr;
        }
        found = anchors_.emplace(panel.anchor, std::move(anchor)).first;
        uncommitted_ = true;
    }
    if (!panel.visual) {
        hr = dcomp_->CreateVisual(&panel.visual);
        if (FAILED(hr)) return hr;
    }
    const SIZE size{ panel.bounds.right - panel.bounds.left, panel.bounds.bottom - panel.bounds.top };
    if (size.cx <= 0 || size.cy <= 0) return E_INVALIDARG;
    if (panel.chain && (size.cx != panel.chainSize.cx || size.cy != panel.chainSize.cy)) {
        panel.target.Reset();
        hr = panel.chain->ResizeBuffers(0, size.cx, size.cy, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            panel.chain.Reset();  // made again below
        } else {
            panel.chainSize = size;
        }
    }
    if (!panel.chain) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = size.cx;
        desc.Height = size.cy;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 3;  // a second picture in the same frame must not wait for DWM to let one go
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        hr = factory_->CreateSwapChainForComposition(device_.Get(), &desc, nullptr, &panel.chain);
        if (SUCCEEDED(hr)) hr = panel.visual->SetContent(panel.chain.Get());
        if (FAILED(hr)) {
            panel.chain.Reset();
            return hr;
        }
        panel.chainSize = size;
        uncommitted_ = true;
    }
    if (!panel.target) {
        ComPtr<ID3D11Texture2D> buffer;
        hr = panel.chain->GetBuffer(0, IID_PPV_ARGS(&buffer));
        if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(buffer.Get(), nullptr, &panel.target);
        if (FAILED(hr)) return hr;
        panel.dirty = true;
    }
    return S_OK;
}

// Only from JavaScript's jobs, after the window is where the bounds say: during BeforeMove the window has
// not moved yet, and the offset inside it does not change with a move anyway.
void Engine::Position(Panel& panel) {
    POINT client{ 0, 0 };
    if (!panel.visual || !ClientToScreen(panel.anchor, &client)) return;
    const POINT offset{ panel.bounds.left - client.x, panel.bounds.top - client.y };
    if (offset.x == panel.offset.x && offset.y == panel.offset.y) return;
    panel.visual->SetOffsetX(static_cast<float>(offset.x));
    panel.visual->SetOffsetY(static_cast<float>(offset.y));
    panel.offset = offset;
    uncommitted_ = true;
}

void Engine::Attach(Panel& panel, bool attach) {
    if (panel.inTree == attach || !panel.visual) return;
    auto found = anchors_.find(panel.anchor);
    if (found == anchors_.end()) return;
    const HRESULT hr = attach ? found->second.root->AddVisual(panel.visual.Get(), FALSE, nullptr)
                              : found->second.root->RemoveVisual(panel.visual.Get());
    if (SUCCEEDED(hr)) {
        panel.inTree = attach;
        uncommitted_ = true;
    }
    Count();
}

void Engine::Render(Panel& panel, bool boxes, bool hold) {
    if (!panel.target || !backdrop_.view) {
        panel.stale = false;  // nothing to draw yet; a stale flag here would keep the loop waking
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    backdrop_.texture->GetDesc(&desc);
    const SIZE size{ static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height) };
    const POINT origin{ backdrop_.area.left, backdrop_.area.top };
    // A drag redraws from the last screen read, shifted to where the window is about to be. Box lenses
    // would sit that shift away from the bubbles. The window edge stays; the boxes come back when it stops.
    const std::vector<Shape> none;
    HRESULT hr = lens_.Draw(device_.Get(), context_.Get(), backdrop_.view.Get(), size, origin, backdropVersion_,
                            panel.bounds, panel.look, boxes ? panel.shapes : none, panel.scratch, panel.target.Get());
    if (SUCCEEDED(hr) && !hold) hr = panel.chain->Present(0, 0);
    panel.held = hold;
    if (DeviceGone(hr)) {
        lost_ = true;
        return;
    }
    panel.boxesOn = boxes;
    if (boxes) panel.dirty = panel.stale = false;
    else {
        panel.dirty = false;
        panel.stale = true;
    }
    ++counters_.renders;
}

// Reads the screen when it is due (or when the glass has moved past what was read), then draws every
// shown panel whose picture is out of date.
void Engine::Tick(int64_t now, bool premove, bool hold) {
    if (lost_) return;
    if (source_ == Source::Magnifier) TakeRead(now);
    const Panel* first = nullptr;
    bool wantMagnifier = false;
    for (const auto& [id, panel] : panels_) {
        if (!panel.shown) continue;
        if (!first) first = &panel;
        wantMagnifier = wantMagnifier || panel.capturable;
    }
    if (!first) {
        if (source_ != Source::None && now - lastShownUs_ >= kReleaseUs) {
            reader_.Close();
            duplicator_.Close();
            backdrop_ = Backdrop{};
            ++backdropVersion_;
            source_ = Source::None;
        }
        nextGrabUs_ = 0;
        return;
    }
    lastShownUs_ = now;
    if (now - periodCheckedUs_ >= 1000000) {
        counters_.periodUs = FrameUsFor(MonitorFromRect(&first->bounds, MONITOR_DEFAULTTONEAREST));
        periodCheckedUs_ = now;
    }
    const bool dragging = premove || now - lastMoveUs_ < counters_.periodUs;
    auto renderPanels = [&] {
        for (auto& [id, panel] : panels_) {
            if (!panel.shown) continue;
            const bool boxes = !dragging;
            if (panel.dirty || panel.boxesOn != boxes || (panel.stale && boxes)) Render(panel, boxes, hold);
        }
    };
    if (wantMagnifier) {
        if (!premove) renderPanels();
        GrabMagnifier(now, premove);
        if (premove && !lost_) renderPanels();
    } else {
        if (!premove && now >= nextGrabUs_) PollDuplication(now);
        if (!lost_) renderPanels();
    }
}

// Asks for a magnifier read when the glass needs one. A premove never waits for it: it draws from what was
// read last, and the read lands a frame later.
void Engine::GrabMagnifier(int64_t now, bool premove) {
    const bool moving = now - lastMoveUs_ < kMoveHoldUs;
    const LONG margin = moving ? kDragMarginPx : kMarginPx;
    const RECT needed = Around(moving && !premove ? kAheadPx : 0);
    if (IsRectEmpty(&needed)) {
        nextGrabUs_ = now + counters_.periodUs;
        return;
    }
    const bool covered = source_ == Source::Magnifier && backdrop_.Holds(needed);
    // No timed reads mid-drag: what changed behind the glass meanwhile is read when the drag stops.
    const bool due = !premove && !moving && now >= nextGrabUs_;
    if (covered && !due) {
        if (now >= nextGrabUs_) nextGrabUs_ = now + counters_.periodUs;
        return;
    }
    if (reader_.busy()) return;
    if (source_ != Source::Magnifier) {
        duplicator_.Close();
        backdrop_.area = {};
        ++backdropVersion_;
        source_ = Source::Magnifier;
    }
    std::vector<HWND> leaveOut;  // the windows the glass sits in: the glass must not see itself
    for (const auto& [hwnd, anchor] : anchors_) leaveOut.push_back(hwnd);
    for (const auto& [id, panel] : panels_) {
        const HWND above = panel.above;  // not std::find: that links 300 KB of vector code into the addon
        if (above && std::none_of(leaveOut.begin(), leaveOut.end(), [above](HWND out) { return out == above; }))
            leaveOut.push_back(above);
    }
    ++counters_.magGrabs;
    const RECT drag = Around(kDragMarginPx);  // at rest, have the drag's wider read ready so a drag never makes one
    const SIZE warm = moving ? SIZE{} : SIZE{ drag.right - drag.left, drag.bottom - drag.top };
    reader_.Request(Around(margin), leaveOut, wake_, device_.Get(), warm);
    const int64_t period = counters_.periodUs;
    nextGrabUs_ = now + (now - lastChangeUs_ >= kSettleUs ? kMagnifierIdleUs : period);
    const int64_t phase = static_cast<int64_t>(period * kReadPhase);
    if (const int64_t at = NextVblankPhaseUs(nextGrabUs_ - period / 2, phase)) nextGrabUs_ = at;
}

void Engine::TakeRead(int64_t now) {
    switch (reader_.Take(backdrop_)) {
        case MagnifierReader::Result::Changed:
            ++backdropVersion_;
            lastChangeUs_ = now;
            for (auto& [id, panel] : panels_) panel.stale = true;
            break;
        case MagnifierReader::Result::Unchanged:
            ++counters_.magUnchanged;
            break;
        default:
            break;
    }
}

// shortcut: one monitor (the first shown panel's) is duplicated; glass on a second monitor samples the edge
// of the first. Duplicate per monitor for glass that spans screens.
void Engine::PollDuplication(int64_t now) {
    HMONITOR monitor = nullptr;
    for (const auto& [id, panel] : panels_) {
        if (panel.shown) {
            monitor = MonitorFromRect(&panel.bounds, MONITOR_DEFAULTTONEAREST);
            break;
        }
    }
    if (source_ != Source::Duplication || !duplicator_.open() || duplicator_.monitor() != monitor) {
        if (now < retryDuplicationUs_) {
            nextGrabUs_ = retryDuplicationUs_;
            return;
        }
        reader_.Close();
        backdrop_ = Backdrop{};  // a magnifier texture is immutable: duplication copies into a texture of its own
        ++backdropVersion_;
        source_ = Source::Duplication;
        if (FAILED(duplicator_.Open(device_.Get(), monitor))) {
            retryDuplicationUs_ = now + kRetryUs;
            nextGrabUs_ = retryDuplicationUs_;
            return;
        }
    }
    const HRESULT hr = duplicator_.Poll(device_.Get(), context_.Get(), backdrop_);
    if (hr == S_OK) {
        ++backdropVersion_;
        ++counters_.ddaFrames;
        lastChangeUs_ = now;
        for (auto& [id, panel] : panels_) panel.stale = true;
    } else if (DeviceGone(hr)) {
        lost_ = true;
    }
    const int64_t period = counters_.periodUs;
    nextGrabUs_ = now + (now - lastChangeUs_ >= kSettleUs ? 2 * period : std::max<int64_t>(period / 2, 4000));
}

// The screen the shown, capturable glass needs: its bounds plus the blur's reach plus `pad`.
RECT Engine::Around(LONG pad) const {
    RECT all{}, glass{};
    for (const auto& [id, panel] : panels_) {
        if (!panel.shown || !panel.capturable) continue;
        RECT r = panel.bounds;
        UnionRect(&glass, &glass, &r);
        const LONG grow = Lens::Reach(panel.look) + pad;
        InflateRect(&r, grow, grow);
        UnionRect(&all, &all, &r);
    }
    const RECT screen = VirtualScreen();
    IntersectRect(&all, &all, &screen);
    // Magnification.dll reads past its buffer, and takes the process with it, when asked for more than the primary
    // screen's size. The most it may read stays centered on the glass, so every `pad` is cut at the same place.
    const LONG w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    const LONG x = (glass.left + glass.right - w) / 2, y = (glass.top + glass.bottom - h) / 2;
    const RECT most{ x, y, x + w, y + h };
    IntersectRect(&all, &all, &most);
    return all;
}

Engine::Panel* Engine::Find(int id) {
    auto it = panels_.find(id);
    return it == panels_.end() ? nullptr : &it->second;
}

void Engine::Count() {
    int embedded = 0;
    for (const auto& [id, panel] : panels_) embedded += panel.visual && anchors_.count(panel.anchor) ? 1 : 0;
    counters_.embeddedPanels = embedded;
    counters_.panels = static_cast<int32_t>(panels_.size());
}

}  // namespace lw
