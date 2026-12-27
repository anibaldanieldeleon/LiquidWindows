#include "lens.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace lw {
namespace {

// One HLSL source, three entry points. `cover` draws a single triangle over the whole target.
constexpr char kShader[] = R"(
cbuffer Params : register(b0) {
    float2 origin;    // input texel that output pixel (0,0) reads
    float2 invInput;  // 1 / input size
    float2 stepDir;   // blur direction, one texel
    float sigma;
    int taps;
    float2 size;      // glass pass: panel size in pixels
    float radius;
    float dpr;
    float strength;
    float saturation;
    float2 unused;
};
// Boxes that are lenses of their own: per box its rect (x, y, w, h), clip (left, top, right, bottom)
// and (radius, dimBright, bend, 0). Inside a box its lens replaces the window's, so glass never stacks.
cbuffer Shapes : register(b1) {
    uint shapeCount;
    float3 shapePad;
    float4 shapes[192];
};
Texture2D input : register(t0);
SamplerState edge_ : register(s0);

// How far in (points) the glass t points from its edge shows the backdrop, one value per half point
// (each the median of its bin, so it sits at i/2 + 1/4). Zero by 19.5 pt. Up to the fold at 13.5 pt it
// runs backwards: the outer band shows a squeezed mirror of what lies further in.
static const float profile[41] = {
    50.56, 43.71, 39.14, 35.46, 32.34, 29.67, 27.23, 25.01, 23.02, 21.17, 19.49, 17.88, 16.44,
    15.05, 13.79, 12.62, 11.43, 10.39, 9.42, 8.48, 7.62, 6.78, 6.02, 5.35, 4.68, 4.08, 3.55,
    3.02, 2.55, 2.11, 1.71, 1.37, 1.05, 0.80, 0.57, 0.39, 0.25, 0.12, 0.05, 0.0, 0.0 };

float bendPt(float depthPt) {
    float x = clamp(depthPt * 2.0 - 0.5, 0.0, 40.0);
    uint i = min((uint)x, 39u);
    return lerp(profile[i], profile[i + 1], x - i);
}

float4 cover(uint v : SV_VertexID) : SV_Position {
    float2 corner = float2((v << 1) & 2, v & 2);
    return float4(corner.x * 2.0 - 1.0, 1.0 - corner.y * 2.0, 0.0, 1.0);
}

float4 blur(float4 at : SV_Position) : SV_Target {
    float2 here = origin + at.xy;
    float4 total = 0.0;
    float weights = 0.0;
    for (int k = -taps; k <= taps; ++k) {
        float w = exp(-0.5 * k * k / (sigma * sigma));
        total += w * input.SampleLevel(edge_, (here + stepDir * k) * invInput, 0);
        weights += w;
    }
    return total / weights;
}

// Signed distance to a rounded rect's edge (negative inside) and the outward direction there. pe is the
// corner's superellipse exponent: 2 is a circle (the window), 2^1.2 matches the page's corner-shape.
void edgeOf(float2 p, float2 centre, float2 half, float r, float pe, out float edge, out float2 outward) {
    float2 fromCentre = p - centre;
    float2 side = fromCentre < 0.0 ? -1.0 : 1.0;
    float2 past = abs(fromCentre) - (half - r);
    if (past.x > 0.0 && past.y > 0.0) {
        float2 q = past / max(r, 0.001);
        edge = (pow(pow(q.x, pe) + pow(q.y, pe), 1.0 / pe) - 1.0) * r;
        outward = normalize(pow(q, pe - 1.0) + 1e-6);
    } else {
        edge = max(past.x, past.y) - r;
        outward = past.x > past.y ? float2(1.0, 0.0) : float2(0.0, 1.0);
    }
    outward *= side;
}

// White text needs a dark box, so a box can pull down what is bright behind it: brightness up to 0.2 stays as
// it is, white ends at 0.33, and hues keep their ratio. That leaves white text at 4.5:1 or better.
float3 pullDownBright(float3 c, float amount) {
    float grey = dot(c, float3(0.2126, 0.7152, 0.0722));
    float low = 0.33 - 0.13 * exp(-max(grey - 0.2, 0.0) / 0.13);
    return c * lerp(1.0, min(grey, low) / max(grey, 0.001), amount);
}

float3 lensAt(float2 at, float edge, float2 outward, float dimBright, float bend) {
    float depthPt = max(-edge, 0.0) / dpr;
    float2 from = at - outward * bendPt(depthPt) * strength * bend * dpr;
    float3 c = input.SampleLevel(edge_, (origin + from) * invInput, 0).rgb;
    float grey = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = pullDownBright(lerp(grey.xxx, c, saturation), dimBright);
    // Measured tint: 0.95 x backdrop + 24.6/255, turning into 0.84 x + 69/255 over the outermost point.
    float rim = saturate(1.0 - depthPt);
    return c * lerp(0.95, 0.84, rim) + lerp(24.6, 69.0, rim) / 255.0;
}

float4 glass(float4 at : SV_Position) : SV_Target {
    float edge;
    float2 outward;
    edgeOf(at.xy, size * 0.5, size * 0.5, radius, 2.0, edge, outward);
    float3 c = lensAt(at.xy, edge, outward, 0.0, 1.0);
    for (uint i = 0; i < shapeCount; ++i) {
        float4 box = shapes[i * 3];
        float4 clip = shapes[i * 3 + 1];
        float2 half = box.zw * 0.5;
        float2 centre = box.xy + half;
        if (any(at.xy < clip.xy) || any(at.xy >= clip.zw) || any(abs(at.xy - centre) > half + 1.0)) continue;
        float e;
        float2 o;
        edgeOf(at.xy, centre, half, min(shapes[i * 3 + 2].x, min(half.x, half.y)), 2.2974, e, o);
        float k = saturate(0.5 - e);
        if (k > 0.0) c = lerp(c, lensAt(at.xy, e, o, shapes[i * 3 + 2].y, shapes[i * 3 + 2].z), k);
    }
    float inside = saturate(0.5 - edge);
    return float4(saturate(c) * inside, inside);
}
)";

// Mirrors cbuffer Params: four 16-byte rows.
struct PassParams {
    float origin[2];
    float invInput[2];
    float stepDir[2];
    float sigma;
    int taps;
    float size[2];
    float radius;
    float dpr;
    float strength;
    float saturation;
    float unused[2];
};
static_assert(sizeof(PassParams) == 64, "PassParams must match the shader's cbuffer");

// Mirrors cbuffer Shapes.
struct ShapeParams {
    uint32_t count;
    float pad[3];
    float boxes[kMaxShapes * 3][4];
};
static_assert(sizeof(ShapeParams) == 16 + kMaxShapes * 48, "ShapeParams must match the shader's cbuffer");

HRESULT Compile(const char* entry, const char* profile, ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> errors;
    return D3DCompile(kShader, sizeof(kShader) - 1, "liquidWindows", nullptr, nullptr, entry, profile,
                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
}

}  // namespace

HRESULT Lens::Init(ID3D11Device* device) {
    ComPtr<ID3DBlob> vs, blurPs, glassPs;
    HRESULT hr = Compile("cover", "vs_5_0", vs);
    if (SUCCEEDED(hr)) hr = Compile("blur", "ps_5_0", blurPs);
    if (SUCCEEDED(hr)) hr = Compile("glass", "ps_5_0", glassPs);
    if (SUCCEEDED(hr)) hr = device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &cover_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(blurPs->GetBufferPointer(), blurPs->GetBufferSize(), nullptr, &blur_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(glassPs->GetBufferPointer(), glassPs->GetBufferSize(), nullptr, &glass_);
    if (FAILED(hr)) return hr;

    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(PassParams);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = device->CreateBuffer(&cb, nullptr, &params_);
    if (FAILED(hr)) return hr;
    cb.ByteWidth = sizeof(ShapeParams);
    hr = device->CreateBuffer(&cb, nullptr, &shapes_);
    if (FAILED(hr)) return hr;

    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    return device->CreateSamplerState(&sampler, &clamp_);
}

LONG Lens::Reach(const Look& look) {
    return look.blurPx > 0.3f ? std::min<LONG>(48, static_cast<LONG>(std::ceil(3 * look.blurPx)) + 1) : 0;
}

HRESULT Lens::FitScratch(ID3D11Device* device, Scratch& scratch, UINT width, UINT height) {
    if (scratch.across && scratch.width == width && scratch.height == height) return S_OK;
    scratch = Scratch{};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &scratch.across);
    if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&desc, nullptr, &scratch.down);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(scratch.across.Get(), nullptr, &scratch.acrossTarget);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(scratch.down.Get(), nullptr, &scratch.downTarget);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(scratch.across.Get(), nullptr, &scratch.acrossView);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(scratch.down.Get(), nullptr, &scratch.downView);
    if (FAILED(hr)) {
        scratch = Scratch{};
        return hr;
    }
    scratch.width = width;
    scratch.height = height;
    return S_OK;
}

void Lens::Pass(ID3D11DeviceContext* context, ID3D11PixelShader* shader, ID3D11ShaderResourceView* input,
                ID3D11RenderTargetView* output, UINT width, UINT height, const void* params) {
    ID3D11ShaderResourceView* none = nullptr;
    context->PSSetShaderResources(0, 1, &none);  // the previous output may be this pass's input
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(params_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        memcpy(mapped.pData, params, sizeof(PassParams));
        context->Unmap(params_.Get(), 0);
    }
    context->OMSetRenderTargets(1, &output, nullptr);
    D3D11_VIEWPORT viewport{ 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
    context->RSSetViewports(1, &viewport);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(cover_.Get(), nullptr, 0);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, params_.GetAddressOf());
    context->PSSetSamplers(0, 1, clamp_.GetAddressOf());
    context->PSSetShaderResources(0, 1, &input);
    context->Draw(3, 0);
    context->OMSetRenderTargets(0, nullptr, nullptr);
}

HRESULT Lens::Draw(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* backdrop,
                   SIZE backdropSize, POINT backdropOrigin, uint64_t backdropVersion, const RECT& panel,
                   const Look& look, const std::vector<Shape>& shapes, Scratch& scratch,
                   ID3D11RenderTargetView* target, float boxBend) {
    const LONG width = panel.right - panel.left;
    const LONG height = panel.bottom - panel.top;
    if (width <= 0 || height <= 0 || backdropSize.cx <= 0 || backdropSize.cy <= 0) return E_INVALIDARG;
    const LONG reach = Reach(look);
    const UINT sw = static_cast<UINT>(width + 2 * reach);
    const UINT sh = static_cast<UINT>(height + 2 * reach);
    HRESULT hr = FitScratch(device, scratch, sw, sh);
    if (FAILED(hr)) return hr;

    const bool blurCached =
        scratch.downView && backdropVersion != 0 && scratch.blurVersion == backdropVersion &&
        scratch.blurBackdrop == backdrop && scratch.blurBackdropSize.cx == backdropSize.cx &&
        scratch.blurBackdropSize.cy == backdropSize.cy && scratch.blurBackdropOrigin.x == backdropOrigin.x &&
        scratch.blurBackdropOrigin.y == backdropOrigin.y && EqualRect(&scratch.blurPanel, &panel) &&
        scratch.blurPx == look.blurPx && scratch.blurReach == reach;

    PassParams p{};
    if (!blurCached) {
        p.sigma = std::max(look.blurPx, 0.01f);
        p.taps = reach > 0 ? reach - 1 : 0;
        // Across: scratch pixel (0,0) is screen point (panel - reach).
        p.origin[0] = static_cast<float>(panel.left - reach - backdropOrigin.x);
        p.origin[1] = static_cast<float>(panel.top - reach - backdropOrigin.y);
        p.invInput[0] = 1.0f / backdropSize.cx;
        p.invInput[1] = 1.0f / backdropSize.cy;
        p.stepDir[0] = 1;
        Pass(context, blur_.Get(), backdrop, scratch.acrossTarget.Get(), sw, sh, &p);

        p.origin[0] = p.origin[1] = 0;
        p.invInput[0] = 1.0f / sw;
        p.invInput[1] = 1.0f / sh;
        p.stepDir[0] = 0;
        p.stepDir[1] = 1;
        Pass(context, blur_.Get(), scratch.acrossView.Get(), scratch.downTarget.Get(), sw, sh, &p);

        scratch.blurVersion = backdropVersion;
        scratch.blurBackdrop = backdrop;
        scratch.blurBackdropSize = backdropSize;
        scratch.blurBackdropOrigin = backdropOrigin;
        scratch.blurPanel = panel;
        scratch.blurPx = look.blurPx;
        scratch.blurReach = reach;
    } else {
        p.invInput[0] = 1.0f / sw;
        p.invInput[1] = 1.0f / sh;
    }

    p.origin[0] = p.origin[1] = static_cast<float>(reach);
    p.size[0] = static_cast<float>(width);
    p.size[1] = static_cast<float>(height);
    p.radius = std::clamp(look.radiusPx, 0.0f, std::min(width, height) * 0.5f);
    p.dpr = std::max(look.dpr, 0.5f);
    p.strength = look.strength;
    p.saturation = look.saturation;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(shapes_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* out = static_cast<ShapeParams*>(mapped.pData);
        out->count = static_cast<uint32_t>(std::min(shapes.size(), kMaxShapes));
        for (uint32_t i = 0; i < out->count; ++i) {
            const Shape& b = shapes[i];
            const float rows[3][4] = { { b.x, b.y, b.width, b.height },
                                       { b.clipLeft, b.clipTop, b.clipRight, b.clipBottom },
                                       { b.radius, b.dimBright, boxBend, 0 } };
            memcpy(out->boxes[i * 3], rows, sizeof(rows));
        }
        context->Unmap(shapes_.Get(), 0);
    }
    context->PSSetConstantBuffers(1, 1, shapes_.GetAddressOf());
    Pass(context, glass_.Get(), scratch.downView.Get(), target, static_cast<UINT>(width), static_cast<UINT>(height), &p);
    ID3D11ShaderResourceView* none = nullptr;
    context->PSSetShaderResources(0, 1, &none);
    return S_OK;
}

}  // namespace lw
