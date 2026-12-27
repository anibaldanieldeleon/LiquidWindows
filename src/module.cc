// JavaScript surface (index.js wraps it in attach()):
//   isSupported() createPanel(config) destroyPanel(id) showPanel(id, fadeMs) hidePanel(id, fadeMs)
//   setPanelBounds(id, rect) setPanelParams(id, params) setPanelShapes(id, numbers) isPlain(id) _stats() shutdown()
// Rectangles are physical screen pixels. Fades are instant: fadeMs is accepted and ignored.
#include <napi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "engine.h"
#include "follow.h"

namespace {

using lw::Engine;

std::map<int, HWND>& Anchors() {  // panel id -> its window; JavaScript's thread only
    static std::map<int, HWND> anchors;
    return anchors;
}

Napi::Value Fail(Napi::Env env, const std::string& message) {
    Napi::Error::New(env, message).ThrowAsJavaScriptException();
    return env.Undefined();
}

bool Number(const Napi::Object& from, const char* key, double* out) {
    const Napi::Value value = from.Get(key);
    if (!value.IsNumber()) return false;
    const double n = value.As<Napi::Number>().DoubleValue();
    if (!std::isfinite(n)) return false;
    *out = n;
    return true;
}

bool ReadRect(const Napi::Object& from, RECT* out) {
    double x, y, w, h;
    if (!Number(from, "x", &x) || !Number(from, "y", &y) || !Number(from, "width", &w) || !Number(from, "height", &h))
        return false;
    if (w < 1 || h < 1 || w > 32768 || h > 32768 || std::abs(x) > 1e6 || std::abs(y) > 1e6) return false;
    const LONG left = std::lround(x), top = std::lround(y);
    *out = { left, top, left + std::lround(w), top + std::lround(h) };
    return true;
}

// Fields missing from `from` keep their value in `look`.
void ReadLook(const Napi::Object& from, lw::Look* look) {
    double n;
    if (Number(from, "cornerRadius", &n)) look->radiusPx = static_cast<float>(std::max(0.0, n));
    // blurSigma keeps the scale of the earlier renderer, whose half-size passes blurred ~0.94 px on their
    // own and whose kernel gave 0.96 px per unit. Undone here, so 1.7 pt comes out as measured.
    if (Number(from, "blurSigma", &n)) look->blurPx = static_cast<float>(std::sqrt(std::pow(std::max(0.0, n) * 0.96, 2) + 0.89));
    if (Number(from, "displacementScale", &n)) look->strength = static_cast<float>(std::clamp(n / 70, 0.0, 4.0));
    if (Number(from, "saturation", &n)) look->saturation = static_cast<float>(std::clamp(n, 0.0, 4.0));
    // aberrationIntensity is accepted and ignored: the measured glass has no color fringing.
}

bool ReadId(const Napi::CallbackInfo& info, int* id) {
    if (info.Length() < 1 || !info[0].IsNumber()) return false;
    *id = info[0].As<Napi::Number>().Int32Value();
    return *id > 0;
}

Napi::Value IsSupported(const Napi::CallbackInfo& info) {
    std::string error;
    return Napi::Boolean::New(info.Env(), Engine::Get().Start(&error));
}

Napi::Value CreatePanel(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsObject()) return Fail(env, "createPanel needs a config object");
    const Napi::Object config = info[0].As<Napi::Object>();
    lw::PanelSpec spec;
    if (!ReadRect(config, &spec.bounds)) return Fail(env, "createPanel: bad x/y/width/height");
    const Napi::Value handle = config.Get("anchorHwnd");
    if (!handle.IsBuffer() || handle.As<Napi::Buffer<uint8_t>>().Length() < sizeof(HWND))
        return Fail(env, "createPanel: anchorHwnd must be the window's native handle buffer");
    memcpy(&spec.anchor, handle.As<Napi::Buffer<uint8_t>>().Data(), sizeof(HWND));
    if (!IsWindow(spec.anchor)) return Fail(env, "createPanel: anchorHwnd is not a window");
    ReadLook(config, &spec.look);
    double dpr;
    if (Number(config, "dpr", &dpr)) spec.look.dpr = static_cast<float>(std::clamp(dpr, 0.5, 8.0));
    const Napi::Value exclude = config.Get("excludeFromCapture");
    spec.capturable = !(exclude.IsBoolean() && exclude.As<Napi::Boolean>().Value());

    std::string error;
    const int id = Engine::Get().Create(spec, &error);
    if (!id) return Fail(env, "createPanel: " + error);
    lw::Follow(spec.anchor);  // without it the glass still follows, a frame behind
    Anchors()[id] = spec.anchor;
    return Napi::Number::New(env, id);
}

Napi::Value DestroyPanel(const Napi::CallbackInfo& info) {
    int id;
    if (!ReadId(info, &id)) return Fail(info.Env(), "destroyPanel needs a panel id");
    auto found = Anchors().find(id);
    if (found != Anchors().end()) {
        lw::Unfollow(found->second);
        Anchors().erase(found);
    }
    Engine::Get().Destroy(id);
    return info.Env().Undefined();
}

Napi::Value ShowPanel(const Napi::CallbackInfo& info) {
    int id;
    if (!ReadId(info, &id)) return Fail(info.Env(), "showPanel needs a panel id");
    Engine::Get().Show(id, true);
    return info.Env().Undefined();
}

Napi::Value HidePanel(const Napi::CallbackInfo& info) {
    int id;
    if (!ReadId(info, &id)) return Fail(info.Env(), "hidePanel needs a panel id");
    Engine::Get().Show(id, false);
    return info.Env().Undefined();
}

Napi::Value SetPanelBounds(const Napi::CallbackInfo& info) {
    int id;
    RECT bounds;
    if (!ReadId(info, &id) || info.Length() < 2 || !info[1].IsObject() || !ReadRect(info[1].As<Napi::Object>(), &bounds))
        return Fail(info.Env(), "setPanelBounds needs a panel id and a rect");
    Engine::Get().Place(id, bounds);
    return info.Env().Undefined();
}

Napi::Value SetPanelParams(const Napi::CallbackInfo& info) {
    int id;
    if (!ReadId(info, &id) || info.Length() < 2 || !info[1].IsObject())
        return Fail(info.Env(), "setPanelParams needs a panel id and params");
    // Unnamed fields fall back to the glass's defaults.
    lw::Look look;
    ReadLook(info[1].As<Napi::Object>(), &look);
    Engine::Get().Restyle(id, look);
    return info.Env().Undefined();
}

// Boxes that are lenses of their own, 10 numbers each in panel pixels: x, y, width, height, radius, then the
// clip's left, top, right, bottom, then 0 to 1 for pulling down a bright backdrop. An empty list leaves only the window's lens.
Napi::Value SetPanelShapes(const Napi::CallbackInfo& info) {
    int id;
    if (!ReadId(info, &id) || info.Length() < 2 || !info[1].IsArray())
        return Fail(info.Env(), "setPanelShapes needs a panel id and an array of numbers");
    const Napi::Array numbers = info[1].As<Napi::Array>();
    const uint32_t count = std::min<uint32_t>(numbers.Length() / 10, static_cast<uint32_t>(lw::kMaxShapes));
    std::vector<lw::Shape> shapes;
    shapes.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        float v[10];
        bool ok = true;
        for (uint32_t k = 0; k < 10 && ok; ++k) {
            const Napi::Value n = numbers.Get(i * 10 + k);
            ok = n.IsNumber() && std::isfinite(n.As<Napi::Number>().DoubleValue());
            if (ok) v[k] = static_cast<float>(std::clamp(n.As<Napi::Number>().DoubleValue(), -1e5, 1e5));
        }
        if (!ok || v[2] < 1 || v[3] < 1) continue;
        shapes.push_back({ v[0], v[1], v[2], v[3], std::max(0.0f, v[4]), v[5], v[6], v[7], v[8],
                           std::clamp(v[9], 0.0f, 1.0f) });
    }
    Engine::Get().Reshape(id, std::move(shapes));
    return info.Env().Undefined();
}

Napi::Value IsPlain(const Napi::CallbackInfo& info) {
    int id;
    if (!ReadId(info, &id)) return Fail(info.Env(), "isPlain needs a panel id");
    return Napi::Boolean::New(info.Env(), Engine::Get().Plain(id));
}

Napi::Value Stats(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    const lw::Counters& c = Engine::Get().counters();
    Napi::Object out = Napi::Object::New(env);
    const auto put = [&](const char* key, double value) { out.Set(key, Napi::Number::New(env, value)); };
    put("loopIterations", static_cast<double>(c.loopIterations));
    put("workUs", static_cast<double>(c.workUs));
    put("renders", static_cast<double>(c.renders));
    put("magGrabs", static_cast<double>(c.magGrabs));
    put("magUnchanged", static_cast<double>(c.magUnchanged));
    put("ddaFrames", static_cast<double>(c.ddaFrames));
    put("premoveAsked", static_cast<double>(c.premoveAsked));
    put("premoveOnTime", static_cast<double>(c.premoveOnTime));
    put("premoveLate", static_cast<double>(c.premoveLate));
    put("embedChecks", static_cast<double>(c.embedChecks));
    put("embedLastError", static_cast<double>(c.embedLastError));
    put("embeddedPanels", static_cast<double>(c.embeddedPanels));
    put("panels", static_cast<double>(c.panels));
    put("deviceResets", static_cast<double>(c.deviceResets));
    put("periodUs", static_cast<double>(c.periodUs));
    return out;
}

Napi::Value Shutdown(const Napi::CallbackInfo& info) {
    lw::UnfollowAll();
    Anchors().clear();
    Engine::Get().Stop();
    return info.Env().Undefined();
}

Napi::Object Init(Napi::Env env, Napi::Object exports) {
    exports.Set("isSupported", Napi::Function::New(env, IsSupported));
    exports.Set("createPanel", Napi::Function::New(env, CreatePanel));
    exports.Set("destroyPanel", Napi::Function::New(env, DestroyPanel));
    exports.Set("showPanel", Napi::Function::New(env, ShowPanel));
    exports.Set("hidePanel", Napi::Function::New(env, HidePanel));
    exports.Set("setPanelBounds", Napi::Function::New(env, SetPanelBounds));
    exports.Set("setPanelParams", Napi::Function::New(env, SetPanelParams));
    exports.Set("setPanelShapes", Napi::Function::New(env, SetPanelShapes));
    exports.Set("isPlain", Napi::Function::New(env, IsPlain));
    exports.Set("_stats", Napi::Function::New(env, Stats));
    exports.Set("shutdown", Napi::Function::New(env, Shutdown));
    return exports;
}

}  // namespace

NODE_API_MODULE(liquidwindows, Init)
