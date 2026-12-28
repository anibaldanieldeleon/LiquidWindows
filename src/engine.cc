#include "engine.h"

#include <algorithm>
#include <climits>
#include <memory>

#include "clock.h"
#include "layout.h"
#include "os_compat.h"

namespace lw {
namespace {

constexpr LONG kMarginPx = 48;               // extra screen read around the still glass, so small moves need no new read
// While dragging: a read that lands mid-drag knocks the glass out of step with the window for a frame or
// two (measured: 18% of fast-drag frames with reads every 24 px, 9% with every 150 px), so drags read wide.
constexpr LONG kDragMarginPx = 300;
constexpr LONG kAheadPx = 32;  // during a drag, read again once the glass is this close to the edge of what was read
constexpr int64_t kMoveHoldUs = 150000;      // a window moved this recently is still being dragged; its boxes don't bend
constexpr int64_t kSettleUs = 1000000;       // the screen behind unchanged this long: slow the reads down
constexpr int64_t kMagnifierIdleUs = 66667;  // magnifier reads while nothing changes (15 per second)
constexpr int64_t kReleaseUs = 3000000;      // no glass shown this long: let go of the capture
constexpr int64_t kRetryUs = 250000;
constexpr int64_t kCannotUs = 5000000;       // a screen that cannot be duplicated at all is asked again this rarely
constexpr int64_t kBlindUs = 500000;         // asked this long for a read and got none (locked, for one): plain tint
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

SIZE MainScreen() {
    return { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}

// The colors Windows' own Mica falls back to, by the user's light or dark setting for apps.
uint32_t PlainColor() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light ? 0xFFF3F3F3 : 0xFF202020;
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
        {
            std::lock_guard<std::mutex> lock(jobsLock_);
            plainIds_.erase(id);
        }
        Attach(it->second, false);
        const HWND anchor = it->second.anchor;
        panels_.erase(it);
        {
            std::lock_guard<std::mutex> lock(dcompLock_);
            auto sit = stageSlots_.find(anchor);
            if (sit != stageSlots_.end()) {
                sit->second.erase(id);
                if (sit->second.empty()) stageSlots_.erase(sit);
            }
        }
        const bool anchorUsed = std::any_of(panels_.begin(), panels_.end(),
                                            [anchor](const auto& entry) { return entry.second.anchor == anchor; });
        if (!anchorUsed) {
            {
                std::lock_guard<std::mutex> lock(dcompLock_);
                if (dcomp_) dcomp_->Commit();  // the visual leaves before its target does
            }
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
        Position(id, *panel);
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
        panel->dirty = true;  // drawn after the last job, once: an app may place its glass a thousand times a second
        if (panel->shown) Position(id, *panel);  // shows with the picture, at the round's Commit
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

bool Engine::Plain(int id) {
    std::lock_guard<std::mutex> lock(jobsLock_);
    return plainIds_.count(id) != 0;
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

bool Engine::CommitStage(HWND anchor, POINT stageOrigin, const std::vector<std::pair<int, RECT>>& pieces) {
    if (!running_ || pieces.empty()) return false;
    bool moved = false;
    {
        std::lock_guard<std::mutex> lock(dcompLock_);
        if (!dcomp_) return false;
        auto ait = stageSlots_.find(anchor);
        if (ait == stageSlots_.end()) return false;
        for (const auto& [id, bounds] : pieces) {
            auto pit = ait->second.find(id);
            if (pit == ait->second.end() || !pit->second.visual) continue;
            const POINT next{ bounds.left - stageOrigin.x, bounds.top - stageOrigin.y };
            if (next.x == pit->second.offset.x && next.y == pit->second.offset.y) continue;
            pit->second.visual->SetOffsetX(static_cast<float>(next.x));
            pit->second.visual->SetOffsetY(static_cast<float>(next.y));
            pit->second.offset = next;
            moved = true;
        }
        if (moved && FAILED(dcomp_->Commit())) {
            for (auto& [id, slot] : ait->second) slot.offset = {LONG_MIN, LONG_MIN};
            return false;
        }
    }
    return moved;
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
    SetThreadRealPixels();  // real pixels in any app (no-op before Windows 10 1703)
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
        if (uncommitted_) {
            std::lock_guard<std::mutex> lock(dcompLock_);
            if (dcomp_) dcomp_->Commit();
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
        int64_t wake = INT64_MAX;
        for (const auto& [id, panel] : panels_) {
            if (!panel.shown) continue;
            // A read that is out wakes us when it is done, or it never comes and the glass goes plain.
            const bool magnified = Magnified(panel);
            if (magnified && magnified_.open && reader_.busy()) {
                if (panel.drawnFrom != &plain_) wake = std::min(wake, magnified_.askedUs + kBlindUs);
            } else {
                wake = std::min(wake, magnified ? magnified_.nextUs : copied_.nextUs);
            }
            if (panel.stale) wake = std::min(wake, lastMoveUs_ + counters_.periodUs.load());
            if (!panel.boxesBend) wake = std::min(wake, lastMoveUs_ + kMoveHoldUs);
        }
        return wake;
    }
    if (magnified_.open || copied_.open) return lastShownUs_ + kReleaseUs;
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
    if (SUCCEEDED(hr)) {
        std::lock_guard<std::mutex> lock(dcompLock_);
        hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&dcomp_));
    }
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
    {
        std::lock_guard<std::mutex> lock(dcompLock_);
        stageSlots_.clear();
        dcomp_.Reset();
    }
    Release(magnified_);
    Release(copied_);
    Release(plain_);
    lens_ = Lens{};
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
    for (auto& [id, panel] : panels_) {
        if (!panel.shown || FAILED(Embed(panel))) continue;
        Position(id, panel);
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
        {
            std::lock_guard<std::mutex> lock(dcompLock_);
            // topmost FALSE: under the window's child windows, where Chromium draws the page.
            hr = dcomp_->CreateTargetForHwnd(panel.anchor, FALSE, &anchor.target);
            if (SUCCEEDED(hr)) hr = dcomp_->CreateVisual(&anchor.root);
            if (SUCCEEDED(hr)) hr = anchor.target->SetRoot(anchor.root.Get());
        }
        if (FAILED(hr)) {
            counters_.embedLastError = hr;
            return hr;
        }
        found = anchors_.emplace(panel.anchor, std::move(anchor)).first;
        uncommitted_ = true;
    }
    if (!panel.visual) {
        {
            std::lock_guard<std::mutex> lock(dcompLock_);
            hr = dcomp_->CreateVisual(&panel.visual);
        }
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
        if (SUCCEEDED(hr)) {
            std::lock_guard<std::mutex> lock(dcompLock_);
            hr = panel.visual->SetContent(panel.chain.Get());
        }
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

// Serialize layout changes with offsets committed on the window thread.
void Engine::Position(int id, Panel& panel) {
    POINT client{ 0, 0 };
    if (!panel.visual || !ClientToScreen(panel.anchor, &client)) return;
    const POINT offset{ panel.bounds.left - client.x, panel.bounds.top - client.y };
    std::lock_guard<std::mutex> lock(dcompLock_);
    StageSlot& slot = stageSlots_[panel.anchor][id];
    slot.visual = panel.visual;
    if (offset.x == slot.offset.x && offset.y == slot.offset.y) {
        panel.offset = offset;
        return;
    }
    panel.visual->SetOffsetX(static_cast<float>(offset.x));
    panel.visual->SetOffsetY(static_cast<float>(offset.y));
    panel.offset = offset;
    slot.offset = offset;
    uncommitted_ = true;
}

void Engine::Attach(Panel& panel, bool attach) {
    if (panel.inTree == attach || !panel.visual) return;
    auto found = anchors_.find(panel.anchor);
    if (found == anchors_.end()) return;
    HRESULT hr;
    {
        std::lock_guard<std::mutex> lock(dcompLock_);
        hr = attach ? found->second.root->AddVisual(panel.visual.Get(), FALSE, nullptr)
                    : found->second.root->RemoveVisual(panel.visual.Get());
    }
    if (SUCCEEDED(hr)) {
        panel.inTree = attach;
        uncommitted_ = true;
    }
    Count();
}

void Engine::Release(Picture& picture) {
    if (&picture == &magnified_) reader_.Close();
    if (&picture == &copied_) copiers_.clear();
    picture = Picture{};
}

// What this panel shows: its source's latest picture, or a plain tint once that source gives none. A locked
// desktop and some remote sessions do that, and an old picture there would be a lie. Duplication never gets
// here: a screen it cannot copy goes to the magnifier.
const Engine::Picture& Engine::PictureFor(const Panel& panel, int64_t now) {
    const Picture& picture = Magnified(panel) ? magnified_ : copied_;
    if (!picture.askedUs || now - picture.askedUs < kBlindUs) return picture;
    if (!plain_.backdrop.view) {
        const uint32_t color = PlainColor();
        const D3D11_TEXTURE2D_DESC desc{ 1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 0 }, D3D11_USAGE_IMMUTABLE,
                                         D3D11_BIND_SHADER_RESOURCE, 0, 0 };
        const D3D11_SUBRESOURCE_DATA pixel{ &color, 4, 0 };
        if (FAILED(device_->CreateTexture2D(&desc, &pixel, &plain_.backdrop.texture)) ||
            FAILED(device_->CreateShaderResourceView(plain_.backdrop.texture.Get(), nullptr, &plain_.backdrop.view)))
            return picture;
        plain_.version = ++versions_;
    }
    return plain_;
}

void Engine::Render(Panel& panel, const Picture& picture, bool still, bool boxesBend, bool hold) {
    panel.boxesBend = boxesBend;
    const Backdrop& backdrop = picture.backdrop;
    if (!panel.target || !backdrop.view) {
        panel.stale = false;  // nothing to draw yet; a stale flag here would keep the loop waking
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    backdrop.texture->GetDesc(&desc);
    const SIZE size{ static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height) };
    const POINT origin{ backdrop.area.left, backdrop.area.top };
    // A drag redraws from the last screen read, shifted to where the window is about to be. Bent, that smears in the
    // boxes, so they bend again once the window has stopped. Their color stays: over a bright window a box without it
    // turns pale, and a drag moves the window in fits, so it would flicker.
    HRESULT hr = lens_.Draw(device_.Get(), context_.Get(), backdrop.view.Get(), size, origin, picture.version,
                            panel.bounds, panel.look, panel.shapes, panel.scratch, panel.target.Get(), boxesBend ? 1.0f : 0.0f);
    if (SUCCEEDED(hr) && !hold) hr = panel.chain->Present(0, 0);
    panel.held = hold;
    if (DeviceGone(hr)) {
        lost_ = true;
        return;
    }
    panel.dirty = false;
    panel.stale = !still;
    panel.drawnFrom = &picture;
    ++counters_.renders;
}

// Reads the screen when it is due (or when the glass has moved past what was read), then draws every
// shown panel whose picture is out of date.
void Engine::Tick(int64_t now, bool premove, bool hold) {
    if (lost_) return;
    TakeRead(now);
    const Panel* first = nullptr;
    bool magnify = false, copy = false;
    for (const auto& [id, panel] : panels_) {
        if (!panel.shown) continue;
        if (!first) first = &panel;
        (panel.capturable ? magnify : copy) = true;
    }
    if (!first) {
        if ((magnified_.open || copied_.open) && now - lastShownUs_ >= kReleaseUs) {
            Release(magnified_);
            Release(copied_);
            Release(plain_);  // so a change of theme shows the next time
        }
        return;
    }
    lastShownUs_ = now;
    if (now - periodCheckedUs_ >= 1000000) {
        counters_.periodUs = FrameUsFor(MonitorFromRect(&first->bounds, MONITOR_DEFAULTTONEAREST));
        periodCheckedUs_ = now;
    }
    if (copy && !premove && now >= copied_.nextUs) CopyScreens(now);
    for (const auto& [id, panel] : panels_) magnify = magnify || (panel.shown && panel.unshared);
    const bool still = !premove && now - lastMoveUs_ >= counters_.periodUs;
    const bool boxesBend = !premove && now - lastMoveUs_ >= kMoveHoldUs;
    auto renderPanels = [&] {
        for (auto& [id, panel] : panels_) {
            if (!panel.shown || lost_) continue;
            if (panel.dirty && FAILED(Embed(panel))) {  // its size may be new
                panel.stale = false;  // nothing to draw on: without these the loop would keep waking
                panel.boxesBend = true;
                continue;
            }
            const Picture& picture = PictureFor(panel, now);
            const bool plain = &picture == &plain_;
            if (plain != (panel.drawnFrom == &plain_)) {
                panel.dirty = true;
                std::lock_guard<std::mutex> lock(jobsLock_);
                if (plain) plainIds_.insert(id);
                else plainIds_.erase(id);
            }
            if (panel.dirty || panel.boxesBend != boxesBend || (panel.stale && still)) Render(panel, picture, still, boxesBend, hold);
        }
    };
    if (!premove) renderPanels();
    if (magnify) GrabMagnifier(now, premove);
    if (premove) renderPanels();
}

// Asks for a magnifier read when the glass needs one. A premove never waits for it: it draws from what was
// read last, and the read lands a frame later.
void Engine::GrabMagnifier(int64_t now, bool premove) {
    const bool moving = now - lastMoveUs_ < kMoveHoldUs;
    const LONG margin = moving ? kDragMarginPx : kMarginPx;
    const RECT needed = Around(moving && !premove ? kAheadPx : 0);
    const int64_t period = counters_.periodUs;
    if (IsRectEmpty(&needed)) {
        magnified_.nextUs = now + period;
        return;
    }
    const bool covered = magnified_.open && magnified_.backdrop.Holds(needed);
    // No timed reads mid-drag: what changed behind the glass meanwhile is read when the drag stops.
    const bool due = !premove && !moving && now >= magnified_.nextUs;
    if (covered && !due) {
        if (now >= magnified_.nextUs) magnified_.nextUs = now + period;
        return;
    }
    if (reader_.busy()) return;
    magnified_.open = true;
    if (!magnified_.askedUs) magnified_.askedUs = now;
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
    magnified_.nextUs = now + (now - magnified_.changeUs >= kSettleUs ? kMagnifierIdleUs : period);
    const int64_t phase = static_cast<int64_t>(period * kReadPhase);
    if (const int64_t at = NextVblankPhaseUs(magnified_.nextUs - period / 2, phase)) magnified_.nextUs = at;
}

void Engine::TakeRead(int64_t now) {
    if (!magnified_.open) return;
    switch (reader_.Take(magnified_.backdrop)) {
        case MagnifierReader::Result::Changed:
            magnified_.version = ++versions_;
            magnified_.changeUs = now;
            for (auto& [id, panel] : panels_) panel.stale = panel.stale || Magnified(panel);
            break;
        case MagnifierReader::Result::Unchanged:
            ++counters_.magUnchanged;
            break;
        default:
            return;
    }
    magnified_.askedUs = 0;
}

// Copies every screen that hidden glass touches into one picture. A screen Windows does not let us duplicate
// (turned, on another graphics card, or locked) leaves its glass to the magnifier.
void Engine::CopyScreens(int64_t now) {
    copied_.open = true;
    std::set<HMONITOR> needed;
    const auto screens = [](const Panel& panel) {
        std::set<HMONITOR> found;
        EnumDisplayMonitors(nullptr, &panel.bounds, [](HMONITOR monitor, HDC, RECT*, LPARAM to) -> BOOL {
            reinterpret_cast<std::set<HMONITOR>*>(to)->insert(monitor);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&found));
        return found;
    };
    for (const auto& [id, panel] : panels_) {
        if (panel.shown && !panel.capturable) needed.merge(screens(panel));
    }
    for (auto it = copiers_.begin(); it != copiers_.end();) it = needed.count(it->first) ? std::next(it) : copiers_.erase(it);
    RECT all{};
    for (HMONITOR monitor : needed) {
        Copier& copier = copiers_[monitor];
        if (!copier.screen.open() && now >= copier.retryUs) {
            const HRESULT hr = copier.screen.Open(device_.Get(), monitor);
            const bool never = hr == DXGI_ERROR_UNSUPPORTED || hr == DXGI_ERROR_NOT_FOUND;
            if (FAILED(hr)) copier.retryUs = now + (never ? kCannotUs : kRetryUs);
        }
        if (copier.screen.open()) UnionRect(&all, &all, &copier.screen.desktop());
    }
    if (!IsRectEmpty(&all) && !EqualRect(&all, &copied_.backdrop.area)) {
        copied_.backdrop.Cover(device_.Get(), context_.Get(), all);
        copied_.version = ++versions_;
    }
    bool changed = false;
    for (auto& [monitor, copier] : copiers_) {
        if (!copier.screen.open()) continue;
        const HRESULT hr = copier.screen.Poll(context_.Get(), copied_.backdrop);
        if (DeviceGone(hr)) lost_ = true;
        changed = changed || hr == S_OK;
    }
    if (changed) {
        copied_.version = ++versions_;
        ++counters_.ddaFrames;
        copied_.changeUs = now;
    }
    for (auto& [id, panel] : panels_) {
        if (!panel.shown || panel.capturable) continue;
        const std::set<HMONITOR> on = screens(panel);
        const bool unshared = std::any_of(on.begin(), on.end(), [&](HMONITOR monitor) { return !copiers_[monitor].screen.open(); });
        panel.stale = panel.stale || changed || unshared != panel.unshared;
        panel.unshared = unshared;
    }
    const int64_t period = counters_.periodUs;
    copied_.nextUs = now + (now - copied_.changeUs >= kSettleUs ? 2 * period : std::max<int64_t>(period / 2, 4000));
}

// The screen the magnified glass needs: its bounds plus the blur's reach plus `pad`.
RECT Engine::Around(LONG pad) const {
    RECT all{}, glass{};
    for (const auto& [id, panel] : panels_) {
        if (!panel.shown || !Magnified(panel)) continue;
        RECT r = panel.bounds;
        UnionRect(&glass, &glass, &r);
        const LONG grow = Lens::Reach(panel.look) + pad;
        InflateRect(&r, grow, grow);
        UnionRect(&all, &all, &r);
    }
    const RECT screen = VirtualScreen();
    IntersectRect(&all, &all, &screen);
    IntersectRect(&glass, &glass, &screen);
    return WorthReading(all, glass, MainScreen());  // every `pad` is cut at the same place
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
