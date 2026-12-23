#include "backdrop.h"

#include <cstring>

namespace lw {

bool Backdrop::Holds(const RECT& r) const {
    return view && r.left >= area.left && r.top >= area.top && r.right <= area.right && r.bottom <= area.bottom;
}

bool Backdrop::Fit(ID3D11Device* device, UINT width, UINT height) {
    if (texture) {
        D3D11_TEXTURE2D_DESC have{};
        texture->GetDesc(&have);
        if (have.Width == width && have.Height == height) return true;
    }
    view.Reset();
    texture.Reset();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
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
        ComPtr<IDXGIOutput1> output1;
        hr = output.As(&output1);
        if (SUCCEEDED(hr)) hr = output1->DuplicateOutput(device, &dup_);
        if (FAILED(hr)) return hr;
        monitor_ = monitor;
        desktop_ = desc.DesktopCoordinates;
        fresh_ = true;
        return S_OK;
    }
    return DXGI_ERROR_NOT_FOUND;
}

HRESULT Duplicator::Poll(ID3D11Device* device, ID3D11DeviceContext* context, Backdrop& into) {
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
        if (into.Fit(device, desc.Width, desc.Height)) {
            context->CopyResource(into.texture.Get(), frame.Get());
            into.area = desktop_;
            result = S_OK;
            fresh_ = false;
        }
    }
    dup_->ReleaseFrame();
    return result;
}

void Duplicator::Close() {
    dup_.Reset();
    monitor_ = nullptr;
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
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // real pixels in any app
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
        bool ok = capturer_.Initialize() &&
                  capturer_.Capture(area, leaveOut, [&](const uint8_t* bgra, UINT stride, UINT width, UINT height) {
                      older_.swap(newest_);
                      newest_.resize(static_cast<size_t>(width) * 4 * height);
                      for (UINT y = 0; y < height; ++y) memcpy(&newest_[static_cast<size_t>(width) * 4 * y], bgra + static_cast<size_t>(stride) * y, width * 4);
                      width_ = width;
                      height_ = height;
                  });
        if (!ok && capturer_.faulted()) capturer_.Shutdown();  // set up again on the next read
        if (ok) capturer_.Prepare(warm.cx, warm.cy);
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
