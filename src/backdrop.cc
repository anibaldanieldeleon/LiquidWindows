#include "backdrop.h"

#include <cstring>

#include "layout.h"
#include "os_compat.h"

namespace lw {

bool Backdrop::Holds(const RECT& r) const {
    return view && r.left >= area.left && r.top >= area.top && r.right <= area.right && r.bottom <= area.bottom;
}

bool Backdrop::Cover(ID3D11Device* device, ID3D11DeviceContext* context, const RECT& wanted) {
    if (texture && EqualRect(&area, &wanted)) return true;
    const Backdrop before = *this;
    view.Reset();
    texture.Reset();
    area = {};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = wanted.right - wanted.left;
    desc.Height = wanted.bottom - wanted.top;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return false;
    if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view))) {
        texture.Reset();
        return false;
    }
    area = wanted;
    RECT kept;  // a screen that shows nothing new sends nothing new either
    if (before.texture && IntersectRect(&kept, &before.area, &area)) {
        const D3D11_BOX from{ static_cast<UINT>(kept.left - before.area.left), static_cast<UINT>(kept.top - before.area.top), 0,
                              static_cast<UINT>(kept.right - before.area.left), static_cast<UINT>(kept.bottom - before.area.top), 1 };
        context->CopySubresourceRegion(texture.Get(), 0, kept.left - area.left, kept.top - area.top, 0, before.texture.Get(), 0, &from);
    }
    return true;
}

HRESULT Duplicator::Open(ID3D11Device* device, HMONITOR monitor) {
    Close();
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&dxgi));
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (FAILED(hr)) return hr;
    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND; ++i, output.Reset()) {
        DXGI_OUTPUT_DESC desc{};
        if (FAILED(output->GetDesc(&desc)) || desc.Monitor != monitor) continue;
        // Duplication hands a turned screen over unturned.
        if (desc.Rotation > DXGI_MODE_ROTATION_IDENTITY) return DXGI_ERROR_UNSUPPORTED;
        ComPtr<IDXGIOutput1> output1;
        hr = output.As(&output1);
        if (SUCCEEDED(hr)) hr = output1->DuplicateOutput(device, &dup_);
        if (FAILED(hr)) return hr;
        desktop_ = desc.DesktopCoordinates;
        fresh_ = true;
        return S_OK;
    }
    return DXGI_ERROR_NOT_FOUND;
}

HRESULT Duplicator::Poll(ID3D11DeviceContext* context, Backdrop& into) {
    if (!dup_) return E_UNEXPECTED;
    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    const HRESULT hr = dup_->AcquireNextFrame(0, &info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return S_FALSE;
    if (FAILED(hr)) {
        Close();
        return hr;
    }
    HRESULT result = S_FALSE;
    ComPtr<ID3D11Texture2D> frame;
    // A frame with no present time only moved the mouse pointer: the image is unchanged. The first frame
    // after Open is taken whatever it says, since nothing was copied yet.
    if ((info.LastPresentTime.QuadPart != 0 || fresh_) && SUCCEEDED(resource.As(&frame))) {
        D3D11_TEXTURE2D_DESC desc{};
        frame->GetDesc(&desc);
        const D3D11_BOX all{ 0, 0, 0, std::min<UINT>(desc.Width, desktop_.right - desktop_.left), std::min<UINT>(desc.Height, desktop_.bottom - desktop_.top), 1 };
        if (into.texture && into.Holds(desktop_)) {
            context->CopySubresourceRegion(into.texture.Get(), 0, desktop_.left - into.area.left, desktop_.top - into.area.top, 0, frame.Get(), 0, &all);
            result = S_OK;
            fresh_ = false;
        }
    }
    dup_->ReleaseFrame();
    return result;
}

void Duplicator::Close() {
    dup_.Reset();
}

void MagnifierReader::Request(const RECT& area, const std::vector<HWND>& leaveOut, HANDLE wake, ID3D11Device* device,
                              SIZE warm) {
    if (busy_) return;
    if (!thread_.joinable()) {
        if (!request_) request_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!request_) return;
        stop_ = false;
        thread_ = std::thread(&MagnifierReader::Run, this);
    }
    {
        std::lock_guard<std::mutex> lock(lock_);
        area_ = area;
        warm_ = warm;
        leaveOut_ = leaveOut;
        wake_ = wake;
        device_ = device;
        pending_ = true;
        done_ = false;
    }
    busy_ = true;
    SetEvent(request_);
}

MagnifierReader::Result MagnifierReader::Take(Backdrop& into) {
    {
        std::lock_guard<std::mutex> lock(lock_);
        if (!done_) return Result::None;
        done_ = false;
    }
    Result result = Result::Failed;
    if (ok_ && same_ && into.texture && EqualRect(&into.area, &readArea_)) {
        result = Result::Unchanged;
    } else if (ok_ && view_) {
        into.texture = std::move(texture_);
        into.view = std::move(view_);
        into.area = readArea_;
        result = Result::Changed;
    } else if (ok_) {
        readArea_ = {};  // unchanged, but `into` lost it meanwhile: the next read makes a texture again
    }
    busy_ = false;
    return result;
}

void MagnifierReader::Close() {
    if (thread_.joinable()) {
        {
            std::lock_guard<std::mutex> lock(lock_);
            stop_ = true;
        }
        SetEvent(request_);
        thread_.join();
    }
    pending_ = done_ = false;
    busy_ = false;
    texture_.Reset();
    view_.Reset();
    device_.Reset();
    newest_.clear();
    older_.clear();
    readArea_ = {};
}

void MagnifierReader::Run() {
    SetThreadRealPixels();  // real pixels in any app (no-op before Windows 10 1703)
    for (;;) {
        MsgWaitForMultipleObjectsEx(1, &request_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        RECT area;
        SIZE warm;
        std::vector<HWND> leaveOut;
        HANDLE wake;
        ComPtr<ID3D11Device> device;
        {
            std::lock_guard<std::mutex> lock(lock_);
            if (stop_) break;
            if (!pending_) continue;
            pending_ = false;
            area = area_;
            warm = warm_;
            leaveOut = leaveOut_;
            wake = wake_;
            device = device_;
        }
        const RECT previous = readArea_;
        // Magnification.dll reads past its buffer, and takes the process with it, when asked for more than the main
        // screen's size.
        const SIZE most{ GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        const std::vector<RECT> tiles = Tiles(area, most);
        bool ok = capturer_.Initialize() && !tiles.empty();
        if (ok) {
            older_.swap(newest_);
            width_ = area.right - area.left;
            height_ = area.bottom - area.top;
            newest_.resize(static_cast<size_t>(width_) * 4 * height_);
        }
        for (const RECT& tile : tiles) {
            if (!ok) break;
            ok = capturer_.Capture(tile, leaveOut, [&](const uint8_t* bgra, UINT stride, UINT width, UINT height) {
                uint8_t* to = &newest_[(static_cast<size_t>(width_) * (tile.top - area.top) + tile.left - area.left) * 4];
                for (UINT y = 0; y < height; ++y) memcpy(to + static_cast<size_t>(width_) * 4 * y, bgra + static_cast<size_t>(stride) * y, width * 4);
            });
        }
        if (!ok && capturer_.faulted()) capturer_.Shutdown();  // set up again on the next read
        if (!ok) readArea_ = {};  // `newest_` may hold half a picture: the next read counts as changed
        if (ok) capturer_.Prepare(std::min(warm.cx, most.cx), std::min(warm.cy, most.cy));
        if (ok) {
            same_ = EqualRect(&previous, &area) && older_ == newest_;
            readArea_ = area;
            texture_.Reset();
            view_.Reset();
        }
        if (ok && !same_) {  // ID3D11Device is free-threaded: making the texture here keeps the engine free
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width_;
            desc.Height = height_;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA pixels{ newest_.data(), width_ * 4, 0 };
            ok = device && SUCCEEDED(device->CreateTexture2D(&desc, &pixels, &texture_)) &&
                 SUCCEEDED(device->CreateShaderResourceView(texture_.Get(), nullptr, &view_));
            if (!ok) readArea_ = {};
        }
        ok_ = ok;
        {
            std::lock_guard<std::mutex> lock(lock_);
            done_ = true;
        }
        SetEvent(wake);
    }
    capturer_.Shutdown();  // its windows belong to this thread
}

}  // namespace lw
