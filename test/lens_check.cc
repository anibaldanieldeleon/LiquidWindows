// Draws the lens off screen (software GPU, no window) and checks the box that pulls down bright backdrops.
//   lens                                   runs the checks
//   lens in.raw W H out.raw x y w h r dim ...  draws those boxes over a BGRA picture
#include "../src/lens.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace lw;

static ComPtr<ID3D11Device> device;
static ComPtr<ID3D11DeviceContext> context;

static std::vector<uint8_t> Draw(Lens& lens, const std::vector<uint8_t>& in, UINT W, UINT H, const std::vector<Shape>& boxes, float dpr, float bend = 1) {
    D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT,
                            D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET };
    D3D11_SUBRESOURCE_DATA data{ in.data(), W * 4 };
    ComPtr<ID3D11Texture2D> from, to, back;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    device->CreateTexture2D(&d, &data, &from);
    device->CreateShaderResourceView(from.Get(), nullptr, &view);
    device->CreateTexture2D(&d, nullptr, &to);
    device->CreateRenderTargetView(to.Get(), nullptr, &target);
    Look look;
    look.radiusPx = 8 * dpr;
    look.blurPx = 1.7f * dpr;
    look.dpr = dpr;
    Scratch scratch;
    const HRESULT hr = lens.Draw(device.Get(), context.Get(), view.Get(), { (LONG)W, (LONG)H }, { 0, 0 }, 1,
                                 { 0, 0, (LONG)W, (LONG)H }, look, boxes, scratch, target.Get(), bend);
    if (FAILED(hr)) { printf("draw failed %08lx\n", hr); exit(1); }
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    device->CreateTexture2D(&d, nullptr, &back);
    context->CopyResource(back.Get(), to.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    context->Map(back.Get(), 0, D3D11_MAP_READ, 0, &m);
    std::vector<uint8_t> out(W * H * 4);
    for (UINT y = 0; y < H; ++y) memcpy(&out[y * W * 4], (uint8_t*)m.pData + y * m.RowPitch, W * 4);
    context->Unmap(back.Get(), 0);
    return out;
}

int main(int argc, char** argv) {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, &context))) return puts("no device"), 1;
    Lens lens;
    if (FAILED(lens.Init(device.Get()))) return puts("the shader does not compile"), 1;
    if (argc >= 11) {
        const UINT W = atoi(argv[2]), H = atoi(argv[3]);
        std::vector<uint8_t> in(W * H * 4);
        FILE* f = fopen(argv[1], "rb");
        if (!f || fread(in.data(), 1, in.size(), f) != in.size()) return puts("bad input"), 1;
        fclose(f);
        const auto n = [&](int i) { return (float)atof(argv[i]); };
        std::vector<Shape> boxes;
        for (int i = 5; i + 5 < argc; i += 6) boxes.push_back({ n(i), n(i + 1), n(i + 2), n(i + 3), n(i + 4), -1e5f, -1e5f, 1e5f, 1e5f, n(i + 5) });
        const auto out = Draw(lens, in, W, H, boxes, 1);
        f = fopen(argv[4], "wb");
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        return 0;
    }
    int failures = 0;
    constexpr UINT W = 400, H = 300;
    // Middle of a 300 x 200 box over one flat color, as R, G, B; and the window's own glass beside the box.
    const auto middle = [&](int r, int g, int b, float dim, bool beside = false) {
        std::vector<uint8_t> in(W * H * 4);
        for (size_t i = 0; i < in.size(); i += 4) { in[i] = (uint8_t)b; in[i + 1] = (uint8_t)g; in[i + 2] = (uint8_t)r; in[i + 3] = 255; }
        const auto out = Draw(lens, in, W, H, { { 50, 50, 300, 200, 16, -1e5f, -1e5f, 1e5f, 1e5f, dim } }, 1);
        const uint8_t* p = &out[((H / 2) * W + (beside ? 30 : W / 2)) * 4];
        return std::vector<int>{ p[2], p[1], p[0] };
    };
    const auto check = [&](const char* what, const std::vector<int>& got, const std::vector<int>& want, int slack) {
        bool ok = true;
        for (int i = 0; i < 3; ++i) ok &= std::abs(got[i] - want[i]) <= slack;
        printf("%s %s: %d %d %d (want %d %d %d)\n", ok ? "ok  " : "FAIL", what, got[0], got[1], got[2], want[0], want[1], want[2]);
        failures += !ok;
    };
    check("white, as on the Mac", middle(255, 255, 255, 0), { 255, 255, 255 }, 1);
    check("white, pulled down", middle(255, 255, 255, 1), { 105, 105, 105 }, 2);
    check("white beside the box stays", middle(255, 255, 255, 1, true), { 255, 255, 255 }, 1);
    check("black stays", middle(0, 0, 0, 1), middle(0, 0, 0, 0), 1);
    check("dark wine stays", middle(70, 30, 45, 1), middle(70, 30, 45, 0), 1);
    check("deep blue stays", middle(20, 30, 200, 1), middle(20, 30, 200, 0), 1);
    // While the window is dragged a box keeps its color and only stops bending.
    {
        const Shape box{ 50, 50, 300, 200, 16, -1e5f, -1e5f, 1e5f, 1e5f, 1 };
        std::vector<uint8_t> white(W * H * 4, 255), stripes = white;
        for (size_t i = 0; i < stripes.size(); ++i) if (i % 4 != 3 && i / 4 % W / 20 % 2) stripes[i] = 0;
        const auto furthest = [&](const std::vector<uint8_t>& in, UINT x0, UINT x1) {  // on the middle row
            const auto rest = Draw(lens, in, W, H, { box }, 1), drag = Draw(lens, in, W, H, { box }, 1, 0);
            int most = 0;
            for (UINT x = x0; x < x1; ++x) most = std::max(most, std::abs(rest[(H / 2 * W + x) * 4] - drag[(H / 2 * W + x) * 4]));
            return most;
        };
        const auto say = [&](const char* what, int got, bool ok) { printf("%s %s: %d\n", ok ? "ok  " : "FAIL", what, got); failures += !ok; };
        const int color = furthest(white, 0, W), middle = furthest(stripes, 80, 320), edge = furthest(stripes, 50, 70);
        say("dragged over white, the same color everywhere", color, color <= 1);
        say("dragged over stripes, the same middle", middle, middle <= 1);
        say("dragged over stripes, the edge doesn't bend", edge, edge > 20);
    }
    int last = -1;
    for (int v = 0; v < 256; v += 5) {  // brighter behind is never darker in front
        const int now = middle(v, v, v, 1)[1];
        if (now < last) { printf("FAIL %d gives %d after %d\n", v, now, last); ++failures; }
        last = now;
    }
    puts(failures ? "FAILED" : "PASS lens");
    return failures;
}
