// The glass itself: Apple's clear Liquid Glass as measured on macOS 26 (phase-shift captures of a real window),
// drawn in three GPU passes: blur the backdrop across, blur it down, then bend, tint and cut out the shape.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace lw {

using Microsoft::WRL::ComPtr;

struct Look {
    float radiusPx = 0;      // corner radius
    float blurPx = 0;        // gaussian sigma
    float strength = 1;      // 1 = the measured lens; displacementScale 70 maps to 1
    float saturation = 1.08f;
    float dpr = 1;
};

// A box on the page (the composer, a sent bubble) that is its own lens. Pixels inside the panel.
struct Shape {
    float x, y, width, height, radius;
    float clipLeft, clipTop, clipRight, clipBottom;  // the box is cut to this
    float dimBright;                                 // 0 to 1: how much a bright backdrop is pulled down
};
constexpr size_t kMaxShapes = 64;

// Two scratch images per panel: the blur goes through them. Sized to the panel plus the blur's reach.
struct Scratch {
    UINT width = 0, height = 0;
    ComPtr<ID3D11Texture2D> across, down;
    ComPtr<ID3D11RenderTargetView> acrossTarget, downTarget;
    ComPtr<ID3D11ShaderResourceView> acrossView, downView;
    uint64_t blurVersion = 0;
    ID3D11ShaderResourceView* blurBackdrop = nullptr;
    SIZE blurBackdropSize{};
    POINT blurBackdropOrigin{};
    RECT blurPanel{};
    float blurPx = -1.0f;
    LONG blurReach = -1;
};

class Lens {
public:
    HRESULT Init(ID3D11Device* device);
    // How far past the panel the blur reads, in pixels.
    static LONG Reach(const Look& look);
    // Draws the glass for a panel at `panel` (screen pixels) into `target` (panel-sized), reading `backdrop`,
    // whose top-left texel is screen point `backdropOrigin`. Skips blur passes when `downView` already holds
    // the blurred backdrop for this `(backdropVersion, backdrop, bounds, blurPx)`. `boxBend` 0 keeps the boxes and
    // their color but shows what is behind them straight.
    HRESULT Draw(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* backdrop,
                 SIZE backdropSize, POINT backdropOrigin, uint64_t backdropVersion, const RECT& panel,
                 const Look& look, const std::vector<Shape>& shapes, Scratch& scratch,
                 ID3D11RenderTargetView* target, float boxBend = 1);

private:
    HRESULT FitScratch(ID3D11Device* device, Scratch& scratch, UINT width, UINT height);
    void Pass(ID3D11DeviceContext* context, ID3D11PixelShader* shader, ID3D11ShaderResourceView* input,
              ID3D11RenderTargetView* output, UINT width, UINT height, const void* params);

    ComPtr<ID3D11VertexShader> cover_;
    ComPtr<ID3D11PixelShader> blur_, glass_;
    ComPtr<ID3D11Buffer> params_, shapes_;
    ComPtr<ID3D11SamplerState> clamp_;
};

}  // namespace lw
