#pragma once
#include "theme_pack.hpp"
#include "theme_shader.hpp"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" {
#include "../third_party/lua/lua.h"
#include "../third_party/lua/lauxlib.h"
#include "../third_party/lua/lualib.h"
}

namespace finputTheme {

inline Vec4 parseHexVec4(const std::string &hex, Vec4 fallback = Vec4(0.f, 0.f, 0.f, 1.f)) {
  if (hex.empty() || hex[0] != '#') return fallback;
  auto hexVal = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  auto byteAt = [&](size_t off) -> int {
    int hi = hexVal(hex[off]), lo = hexVal(hex[off + 1]);
    return (hi < 0 || lo < 0) ? -1 : (hi << 4) | lo;
  };
  if (hex.size() == 7) {
    int r = byteAt(1), g = byteAt(3), b = byteAt(5);
    if (r < 0 || g < 0 || b < 0) return fallback;
    return Vec4(r / 255.f, g / 255.f, b / 255.f, 1.f);
  }
  if (hex.size() == 9) {
    int a = byteAt(1), r = byteAt(3), g = byteAt(5), b = byteAt(7);
    if (a < 0 || r < 0 || g < 0 || b < 0) return fallback;
    return Vec4(r / 255.f, g / 255.f, b / 255.f, a / 255.f);
  }
  return fallback;
}

inline std::vector<Vec4> parseHexListVec4(const std::string &csv) {
  std::vector<Vec4> out;
  size_t pos = 0;
  while (pos < csv.size()) {
    size_t comma = csv.find(',', pos);
    if (comma == std::string::npos) comma = csv.size();
    std::string tok = csv.substr(pos, comma - pos);
    while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
    while (!tok.empty() && tok.back() == ' ') tok.pop_back();
    if (!tok.empty())
      out.push_back(parseHexVec4(tok, Vec4(0.5f, 0.5f, 0.5f, 1.f)));
    pos = comma + 1;
  }
  return out;
}

struct OverlayDrawContext {
  float width = 0.f;
  float height = 0.f;
  float scale = 1.f;
  float time = 0.f;
  float alpha = 1.f;
  bool dark = false;
  std::string layer; // "background", "foreground", "overhang", "ambient", "window"
  std::string lang;  // "zh", "ja", "en"
  float typingPulse = 0.f;
  float selectionPulse = 0.f;
  float voiceRms = 0.f;
  float originX = 0.f;
  float originY = 0.f;
  // Card/pill geometry inside this layer in DIPs (defaults to full layer bounds).
  float cardX = 0.f;
  float cardY = 0.f;
  float cardWidth = 0.f;
  float cardHeight = 0.f;
  float cornerRadius = 0.f;
};

struct LuaPathCmd {
  enum Kind : uint8_t { MoveTo, LineTo, CubicTo, QuadTo, Close };
  Kind kind = MoveTo;
  float x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
};

struct LuaPathDef {
  std::vector<LuaPathCmd> cmds;
  bool closed = false;
  // Factory-owned cached geometry (invalidated if factory pointer changes)
  ID2D1Factory *cachedFactory = nullptr;
  ID2D1PathGeometry *cachedGeo = nullptr;

  ~LuaPathDef() { releaseGeo(); }
  void releaseGeo() {
    if (cachedGeo) {
      cachedGeo->Release();
      cachedGeo = nullptr;
      cachedFactory = nullptr;
    }
  }
  ID2D1PathGeometry *ensureGeometry(ID2D1Factory *factory) {
    if (!factory || cmds.empty()) return nullptr;
    if (cachedGeo && cachedFactory == factory) return cachedGeo;
    releaseGeo();
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (FAILED(geo->Open(&sink)) || !sink) {
      geo->Release();
      return nullptr;
    }
    bool figureOpen = false;
    for (const auto &c : cmds) {
      switch (c.kind) {
      case LuaPathCmd::MoveTo:
        if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->BeginFigure(D2D1::Point2F(c.x, c.y), D2D1_FIGURE_BEGIN_FILLED);
        figureOpen = true;
        break;
      case LuaPathCmd::LineTo:
        if (!figureOpen) {
          sink->BeginFigure(D2D1::Point2F(c.x, c.y), D2D1_FIGURE_BEGIN_FILLED);
          figureOpen = true;
        } else {
          sink->AddLine(D2D1::Point2F(c.x, c.y));
        }
        break;
      case LuaPathCmd::CubicTo:
        if (figureOpen) {
          sink->AddBezier(D2D1::BezierSegment(
              D2D1::Point2F(c.x1, c.y1), D2D1::Point2F(c.x2, c.y2), D2D1::Point2F(c.x, c.y)));
        }
        break;
      case LuaPathCmd::QuadTo:
        if (figureOpen) {
          sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
              D2D1::Point2F(c.x1, c.y1), D2D1::Point2F(c.x, c.y)));
        }
        break;
      case LuaPathCmd::Close:
        if (figureOpen) {
          sink->EndFigure(D2D1_FIGURE_END_CLOSED);
          figureOpen = false;
        }
        break;
      }
    }
    if (figureOpen) sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
      sink->Release();
      geo->Release();
      return nullptr;
    }
    sink->Release();
    cachedFactory = factory;
    cachedGeo = geo;
    return cachedGeo;
  }
};

struct LuaGradStop {
  float pos = 0.f;
  D2D1_COLOR_F color{1, 1, 1, 1};
};

struct LuaGradientDef {
  bool radial = false;
  float x0 = 0, y0 = 0, x1 = 1, y1 = 1; // linear: start->end; radial: center + rx,ry
  std::vector<LuaGradStop> stops;
  ID2D1RenderTarget *cachedTarget = nullptr;
  ID2D1Brush *cachedBrush = nullptr;

  ~LuaGradientDef() { releaseBrush(); }
  void releaseBrush() {
    if (cachedBrush) {
      cachedBrush->Release();
      cachedBrush = nullptr;
      cachedTarget = nullptr;
    }
  }
};

struct DecodedImage {
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> bgra;
};

inline bool decodePngWic(const std::vector<uint8_t> &raw, DecodedImage &out) {
  if (raw.empty()) return false;
  IWICImagingFactory *wic = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic));
  if (FAILED(hr) || !wic) return false;
  bool ok = false;
  IWICStream *stream = nullptr;
  IWICBitmapDecoder *decoder = nullptr;
  IWICBitmapFrameDecode *frame = nullptr;
  IWICFormatConverter *conv = nullptr;
  if (SUCCEEDED(wic->CreateStream(&stream)) &&
      SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE *>(raw.data()),
                                             static_cast<DWORD>(raw.size()))) &&
      SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
      SUCCEEDED(decoder->GetFrame(0, &frame)) &&
      SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
      SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                 WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
    UINT w = 0, h = 0;
    if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 512 && h <= 512) {
      out.width = w;
      out.height = h;
      out.bgra.resize(static_cast<size_t>(w) * h);
      if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.bgra.size() * 4),
                                     reinterpret_cast<BYTE *>(out.bgra.data())))) {
        ok = true;
      }
    }
  }
  if (conv) conv->Release();
  if (frame) frame->Release();
  if (decoder) decoder->Release();
  if (stream) stream->Release();
  wic->Release();
  return ok;
}

class LuaOverlayScript {
public:
  static constexpr size_t kMaxMemoryBytes = 2u * 1024u * 1024u; // 2 MB strict memory cap
  static constexpr int kMaxInstructionsPerCall = 60000;         // Prevents infinite loops
  static constexpr int kMaxDrawCallsPerFrame = 512;
  static constexpr int kMaxTransformDepth = 16;

  LuaOverlayScript() = default;
  LuaOverlayScript(const LuaOverlayScript &) = delete;
  LuaOverlayScript &operator=(const LuaOverlayScript &) = delete;
  ~LuaOverlayScript() { close(); }

  void close() {
    releaseBitmaps();
    if (L) {
      lua_close(L);
      L = nullptr;
    }
    gradientCache.clear();
    ctxRef = LUA_NOREF;
    darkColorsRef = LUA_NOREF;
    lightColorsRef = LUA_NOREF;
    optionsRef = LUA_NOREF;
    memUsed = 0;
    loaded = false;
    disabled = false;
    errorStreak = 0;
    lastDrawCallCount = 0;
    lastError.clear();
    layers.clear();
    decodedImages.clear();
  }

  bool isActiveForLayer(const std::string &layer) const {
    if (!loaded || disabled || !L) return false;
    if (layers.empty()) return true;
    return std::find(layers.begin(), layers.end(), layer) != layers.end();
  }

  bool isLoaded() const { return loaded; }
  bool isDisabled() const { return disabled; }
  int lastDrawCalls() const { return lastDrawCallCount; }
  const std::string &error() const { return lastError; }

  bool load(const std::string &script,
            const std::vector<std::string> &allowedLayers,
            const std::map<std::string, std::vector<uint8_t>> &assets,
            const std::map<std::string, std::string> &options,
            const std::map<std::string, std::string> &colorsDark,
            const std::map<std::string, std::string> &colorsLight) {
    close();
    if (script.empty()) return false;
    layers = allowedLayers;
    savedOptions = options;
    savedDarkColors = colorsDark;
    savedLightColors = colorsLight;

    for (const auto &kv : assets) {
      DecodedImage img;
      if (decodePngWic(kv.second, img))
        decodedImages[kv.first] = std::move(img);
    }

    L = lua_newstate(sandboxAlloc, this);
    if (!L) {
      lastError = "Failed to initialize Lua sandbox.";
      return false;
    }

    // Open strictly sandboxed safe standard libraries ONLY (no io, os, package, debug).
    luaL_requiref(L, "_G", luaopen_base, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1); lua_pop(L, 1);

    // Strip dangerous base globals
    static constexpr const char *kBlocked[] = {
        "dofile", "loadfile", "load", "collectgarbage", "rawget", "rawset", "rawequal", "setmetatable", "getmetatable"
    };
    for (const char *g : kBlocked) {
      lua_pushnil(L);
      lua_setglobal(L, g);
    }

    registerMetatables();
    registerCanvasModule();

    // Load script as text chunk only ("t" forbids binary bytecode!)
    if (luaL_loadbufferx(L, script.data(), script.size(), "@overlay.lua", "t") != LUA_OK) {
      lastError = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua syntax error";
      lua_pop(L, 1);
      disabled = true;
      return false;
    }

    lua_sethook(L, abortHook, LUA_MASKCOUNT, kMaxInstructionsPerCall);
    int status = lua_pcall(L, 0, 0, 0);
    lua_sethook(L, nullptr, 0, 0);
    if (status != LUA_OK) {
      lastError = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua init error";
      lua_pop(L, 1);
      disabled = true;
      return false;
    }

    // Verify on_draw function exists
    lua_getglobal(L, "on_draw");
    bool hasDraw = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (!hasDraw) {
      lastError = "overlay.lua must define function on_draw(ctx)";
      disabled = true;
      return false;
    }

    initCachedContextTables();
    loaded = true;
    return true;
  }

  void releaseBitmaps() {
    for (auto *g : gradientCache)
      if (g) g->releaseBrush();
    for (auto &kv : bitmapCache)
      if (kv.second) kv.second->Release();
    bitmapCache.clear();
    bitmapTarget = nullptr;
    for (auto &kv : textFormatCache)
      if (kv.second) kv.second->Release();
    textFormatCache.clear();
    for (auto &kv : textLayoutCache)
      if (kv.second) kv.second->Release();
    textLayoutCache.clear();
    textWriteFactory = nullptr;
    monoFontResolved = false;
    monoFontFace = L"Consolas";
  }

  bool draw(ID2D1Factory *factory, ID2D1RenderTarget *rt, IDWriteFactory *dwrite,
            ID2D1SolidColorBrush *brush, const OverlayDrawContext &ctx) {
    lastDrawCallCount = 0;
    if (!isActiveForLayer(ctx.layer) || !factory || !rt || !brush)
      return false;

    if (bitmapTarget != rt) {
      for (auto *g : gradientCache)
        if (g) g->releaseBrush();
      for (auto &kv : bitmapCache)
        if (kv.second) kv.second->Release();
      bitmapCache.clear();
      bitmapTarget = rt;
    }
    if (textWriteFactory != dwrite) {
      for (auto &kv : textFormatCache)
        if (kv.second) kv.second->Release();
      textFormatCache.clear();
      for (auto &kv : textLayoutCache)
        if (kv.second) kv.second->Release();
      textLayoutCache.clear();
      textWriteFactory = dwrite;
      monoFontResolved = false;
      monoFontFace = L"Consolas";
    }

    activeFactory = factory;
    activeTarget = rt;
    activeDWrite = dwrite;
    activeBrush = brush;
    activeCtx = ctx;
    drawCallCount = 0;
    clipDepth = 0;
    transformStack.clear();

    D2D1_MATRIX_3X2_F savedTransform;
    rt->GetTransform(&savedTransform);
    baseTransform = D2D1::Matrix3x2F::Scale(ctx.scale, ctx.scale) *
                    D2D1::Matrix3x2F::Translation(ctx.originX, ctx.originY) *
                    savedTransform;
    rt->SetTransform(baseTransform);

    lua_getglobal(L, "on_draw");
    pushDrawContext();

    lua_sethook(L, abortHook, LUA_MASKCOUNT, kMaxInstructionsPerCall);
    int status = lua_pcall(L, 1, 0, 0);
    lua_sethook(L, nullptr, 0, 0);

    // Always restore D2D clip stack and transform even on Lua error
    while (clipDepth > 0) {
      rt->PopAxisAlignedClip();
      --clipDepth;
    }
    rt->SetTransform(savedTransform);

    activeFactory = nullptr;
    activeTarget = nullptr;
    activeDWrite = nullptr;
    activeBrush = nullptr;

    if (status != LUA_OK) {
      lastError = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua runtime error";
      lua_pop(L, 1);
      if (++errorStreak >= 3)
        disabled = true;
      return false;
    }
    errorStreak = 0;
    lastDrawCallCount = drawCallCount;
    return true;
  }

  // Dry-run validation without a real render target (checks compile + 1 frame execution per declared layer).
  bool validateDryRun(std::string &errOut) {
    if (!loaded || disabled || !L) {
      errOut = lastError.empty() ? "Lua script failed to load." : lastError;
      return false;
    }
    activeFactory = nullptr;
    activeTarget = nullptr;
    activeDWrite = nullptr;
    activeBrush = nullptr;
    std::vector<std::string> testLayers = layers.empty()
        ? std::vector<std::string>{"foreground"} : layers;
    for (const auto &lyr : testLayers) {
      activeCtx = OverlayDrawContext{};
      activeCtx.width = 240.f;
      activeCtx.height = lyr == "overhang" ? 16.f : 68.f;
      activeCtx.scale = 1.f;
      activeCtx.time = 1.0f;
      activeCtx.alpha = 1.f;
      activeCtx.dark = false;
      activeCtx.layer = lyr;
      activeCtx.lang = "zh";
      activeCtx.cardX = lyr == "ambient" ? 12.f : 0.f;
      activeCtx.cardY = lyr == "ambient" ? 18.f : 0.f;
      activeCtx.cardWidth = lyr == "ambient" ? 216.f : activeCtx.width;
      activeCtx.cardHeight = lyr == "ambient" ? 34.f : activeCtx.height;
      activeCtx.cornerRadius = 14.f;
      drawCallCount = 0;

      lua_getglobal(L, "on_draw");
      pushDrawContext();
      lua_sethook(L, abortHook, LUA_MASKCOUNT, kMaxInstructionsPerCall);
      int status = lua_pcall(L, 1, 0, 0);
      lua_sethook(L, nullptr, 0, 0);
      if (status != LUA_OK) {
        errOut = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua runtime error";
        lua_pop(L, 1);
        return false;
      }
    }
    return true;
  }

private:
  static constexpr const char *kPathMT = "Finput.Path";
  static constexpr const char *kGradMT = "Finput.Grad";
  static constexpr const char *kCtxMT = "Finput.Ctx";

  lua_State *L = nullptr;
  int ctxRef = LUA_NOREF;
  int darkColorsRef = LUA_NOREF;
  int lightColorsRef = LUA_NOREF;
  int optionsRef = LUA_NOREF;
  size_t memUsed = 0;
  bool loaded = false;
  bool disabled = false;
  int errorStreak = 0;
  int lastDrawCallCount = 0;
  std::string lastError;
  std::vector<std::string> layers;
  std::map<std::string, std::string> savedOptions;
  std::map<std::string, std::string> savedDarkColors;
  std::map<std::string, std::string> savedLightColors;
  std::map<std::string, DecodedImage> decodedImages;

  ID2D1RenderTarget *bitmapTarget = nullptr;
  std::unordered_map<std::string, ID2D1Bitmap *> bitmapCache;
  std::unordered_set<LuaGradientDef *> gradientCache;
  IDWriteFactory *textWriteFactory = nullptr;
  bool monoFontResolved = false;
  const wchar_t *monoFontFace = L"Consolas";
  std::unordered_map<uint64_t, IDWriteTextFormat *> textFormatCache;
  std::unordered_map<std::string, IDWriteTextLayout *> textLayoutCache;
  std::string textKeyScratch;

  // Active per-frame draw state
  ID2D1Factory *activeFactory = nullptr;
  ID2D1RenderTarget *activeTarget = nullptr;
  IDWriteFactory *activeDWrite = nullptr;
  ID2D1SolidColorBrush *activeBrush = nullptr;
  OverlayDrawContext activeCtx;
  D2D1_MATRIX_3X2_F baseTransform{};
  std::vector<D2D1_MATRIX_3X2_F> transformStack;
  int drawCallCount = 0;
  int clipDepth = 0;

  static void *sandboxAlloc(void *ud, void *ptr, size_t osize, size_t nsize) {
    auto *self = static_cast<LuaOverlayScript *>(ud);
    const size_t oldBytes = ptr ? osize : 0;
    if (nsize == 0) {
      if (ptr) {
        self->memUsed = (self->memUsed >= oldBytes) ? (self->memUsed - oldBytes) : 0;
        std::free(ptr);
      }
      return nullptr;
    }
    if (nsize > oldBytes && self->memUsed + (nsize - oldBytes) > kMaxMemoryBytes)
      return nullptr;
    void *next = std::realloc(ptr, nsize);
    if (!next) return nullptr;
    self->memUsed = self->memUsed - oldBytes + nsize;
    return next;
  }

  static void abortHook(lua_State *L, lua_Debug *) {
    luaL_error(L, "overlay script exceeded per-frame instruction limit (%d)", kMaxInstructionsPerCall);
  }

  static LuaOverlayScript *getHost(lua_State *L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "finput_host");
    auto *self = static_cast<LuaOverlayScript *>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return self;
  }

  static D2D1_COLOR_F parseLuaColor(lua_State *L, int idx, float opacity = 1.f) {
    D2D1_COLOR_F c = D2D1::ColorF(1.f, 1.f, 1.f, 1.f);
    if (lua_type(L, idx) == LUA_TNUMBER) {
      uint32_t rgb = static_cast<uint32_t>(lua_tointeger(L, idx));
      c = D2D1::ColorF(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, 1.f);
    } else if (lua_type(L, idx) == LUA_TSTRING) {
      const char *s = lua_tostring(L, idx);
      Vec4 v = parseHexVec4(s ? s : "", Vec4(1.f, 1.f, 1.f, 1.f));
      c = D2D1::ColorF(v.x, v.y, v.z, v.w);
    }
    c.a = std::clamp(c.a * opacity, 0.f, 1.f);
    return c;
  }

  bool canDraw() {
    if (++drawCallCount > kMaxDrawCallsPerFrame) return false;
    return activeTarget != nullptr && activeBrush != nullptr;
  }

  ID2D1Brush *resolveBrush(lua_State *L, int idx, float opacity, bool &needsRelease) {
    needsRelease = false;
    float op = std::clamp(opacity * activeCtx.alpha, 0.f, 1.f);
    if (op <= 0.001f) return nullptr;
    if (auto *g = static_cast<LuaGradientDef *>(luaL_testudata(L, idx, kGradMT))) {
      if (g->stops.size() < 2) return nullptr;
      if (g->cachedBrush && g->cachedTarget == activeTarget) {
        g->cachedBrush->SetOpacity(op);
        return g->cachedBrush;
      }
      g->releaseBrush();
      std::vector<D2D1_GRADIENT_STOP> d2dStops;
      d2dStops.reserve(g->stops.size());
      for (const auto &s : g->stops)
        d2dStops.push_back({std::clamp(s.pos, 0.f, 1.f), s.color});
      ID2D1GradientStopCollection *coll = nullptr;
      if (FAILED(activeTarget->CreateGradientStopCollection(
              d2dStops.data(), static_cast<UINT32>(d2dStops.size()), &coll)) || !coll)
        return nullptr;
      ID2D1Brush *out = nullptr;
      if (!g->radial) {
        ID2D1LinearGradientBrush *lg = nullptr;
        if (SUCCEEDED(activeTarget->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(g->x0, g->y0), D2D1::Point2F(g->x1, g->y1)),
                coll, &lg)) && lg) {
          lg->SetOpacity(op);
          out = lg;
        }
      } else {
        ID2D1RadialGradientBrush *rg = nullptr;
        if (SUCCEEDED(activeTarget->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(g->x0, g->y0), D2D1::Point2F(0, 0), g->x1, g->y1),
                coll, &rg)) && rg) {
          rg->SetOpacity(op);
          out = rg;
        }
      }
      coll->Release();
      if (out) {
        g->cachedTarget = activeTarget;
        g->cachedBrush = out;
        gradientCache.insert(g);
      }
      return out;
    }
    D2D1_COLOR_F c = parseLuaColor(L, idx, op);
    activeBrush->SetColor(c);
    return activeBrush;
  }

  IDWriteTextFormat *ensureTextFormat(float pxSize, bool mono) {
    if (!activeDWrite) return nullptr;
    int qSize = std::clamp(static_cast<int>(std::round(pxSize * 2.f)), 10, 160);
    uint64_t key = (static_cast<uint64_t>(mono ? 1 : 0) << 32) | static_cast<uint64_t>(qSize);
    auto it = textFormatCache.find(key);
    if (it != textFormatCache.end()) return it->second;
    const wchar_t *face = L"Segoe UI";
    if (mono) {
      if (!monoFontResolved) {
        monoFontResolved = true;
        monoFontFace = L"Consolas";
        IDWriteFontCollection *fonts = nullptr;
        UINT idx = 0; BOOL found = FALSE;
        if (SUCCEEDED(activeDWrite->GetSystemFontCollection(&fonts)) && fonts) {
          if (SUCCEEDED(fonts->FindFamilyName(L"Cascadia Mono", &idx, &found)) && found)
            monoFontFace = L"Cascadia Mono";
          fonts->Release();
        }
      }
      face = monoFontFace;
    }
    IDWriteTextFormat *fmt = nullptr;
    if (FAILED(activeDWrite->CreateTextFormat(face, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, qSize * 0.5f, L"", &fmt)) || !fmt)
      return nullptr;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    textFormatCache[key] = fmt;
    return fmt;
  }

  ID2D1Bitmap *ensureBitmap(const std::string &name) {
    if (!activeTarget) return nullptr;
    auto it = bitmapCache.find(name);
    if (it != bitmapCache.end()) return it->second;
    auto dit = decodedImages.find(name);
    if (dit == decodedImages.end()) {
      dit = decodedImages.find("assets/" + name);
      if (dit == decodedImages.end()) return nullptr;
    }
    const auto &img = dit->second;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    ID2D1Bitmap *bmp = nullptr;
    if (FAILED(activeTarget->CreateBitmap(D2D1::SizeU(img.width, img.height),
            img.bgra.data(), img.width * 4, props, &bmp)) || !bmp)
      return nullptr;
    bitmapCache[name] = bmp;
    return bmp;
  }

  // ---- Path userdata methods ----
  static int l_path_gc(lua_State *L) {
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
    p->~LuaPathDef();
    return 0;
  }
  static int l_path_new(lua_State *L) {
    void *mem = lua_newuserdatauv(L, sizeof(LuaPathDef), 0);
    new (mem) LuaPathDef();
    luaL_setmetatable(L, kPathMT);
    return 1;
  }
  static constexpr size_t kMaxPathCmds = 1024;
  static int l_path_moveTo(lua_State *L) {
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
    if (p->cmds.size() < kMaxPathCmds)
      p->cmds.push_back({LuaPathCmd::MoveTo, 0, 0, 0, 0, (float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3)});
    lua_pushvalue(L, 1);
    return 1;
  }
  static int l_path_lineTo(lua_State *L) {
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
    if (p->cmds.size() < kMaxPathCmds)
      p->cmds.push_back({LuaPathCmd::LineTo, 0, 0, 0, 0, (float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3)});
    lua_pushvalue(L, 1);
    return 1;
  }
  static int l_path_cubicTo(lua_State *L) {
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
    if (p->cmds.size() < kMaxPathCmds)
      p->cmds.push_back({LuaPathCmd::CubicTo,
                         (float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3),
                         (float)luaL_checknumber(L, 4), (float)luaL_checknumber(L, 5),
                         (float)luaL_checknumber(L, 6), (float)luaL_checknumber(L, 7)});
    lua_pushvalue(L, 1);
    return 1;
  }
  static int l_path_quadTo(lua_State *L) {
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
    if (p->cmds.size() < kMaxPathCmds)
      p->cmds.push_back({LuaPathCmd::QuadTo,
                         (float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3),
                         0, 0,
                         (float)luaL_checknumber(L, 4), (float)luaL_checknumber(L, 5)});
    lua_pushvalue(L, 1);
    return 1;
  }
  static int l_path_close(lua_State *L) {
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
    p->closed = true;
    if (p->cmds.size() < kMaxPathCmds) p->cmds.push_back({LuaPathCmd::Close});
    lua_pushvalue(L, 1);
    return 1;
  }

  // ---- Gradient userdata ----
  static int l_grad_gc(lua_State *L) {
    auto *g = static_cast<LuaGradientDef *>(luaL_checkudata(L, 1, kGradMT));
    if (auto *self = getHost(L)) self->gradientCache.erase(g);
    g->~LuaGradientDef();
    return 0;
  }
  static void readGradStops(lua_State *L, int tableIdx, LuaGradientDef *g) {
    luaL_checktype(L, tableIdx, LUA_TTABLE);
    lua_Integer n = luaL_len(L, tableIdx);
    if (n > 16) n = 16;
    for (lua_Integer i = 1; i <= n; ++i) {
      lua_rawgeti(L, tableIdx, i);
      if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        float pos = static_cast<float>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 2);
        D2D1_COLOR_F col = parseLuaColor(L, -1, 1.f);
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 3);
        if (lua_isnumber(L, -1)) col.a = std::clamp(static_cast<float>(lua_tonumber(L, -1)), 0.f, 1.f);
        lua_pop(L, 1);
        g->stops.push_back({pos, col});
      }
      lua_pop(L, 1);
    }
  }

  // ---- canvas.* math helpers ----
  static int l_hash(lua_State *L) {
    uint32_t seed = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    seed ^= seed >> 16;
    lua_pushnumber(L, static_cast<double>(seed & 0x00ffffffu) / static_cast<double>(0x01000000u));
    return 1;
  }
  static int l_smoothstep(lua_State *L) {
    double e0 = luaL_checknumber(L, 1), e1 = luaL_checknumber(L, 2), x = luaL_checknumber(L, 3);
    double d = e1 - e0;
    if (std::fabs(d) <= 1e-8) { lua_pushnumber(L, x < e0 ? 0.0 : 1.0); return 1; }
    double t = std::clamp((x - e0) / d, 0.0, 1.0);
    lua_pushnumber(L, t * t * (3.0 - 2.0 * t));
    return 1;
  }
  static int l_clamp(lua_State *L) {
    lua_pushnumber(L, std::clamp(luaL_checknumber(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3)));
    return 1;
  }
  static int l_mix(lua_State *L) {
    double a = luaL_checknumber(L, 1), b = luaL_checknumber(L, 2), t = luaL_checknumber(L, 3);
    lua_pushnumber(L, a + (b - a) * t);
    return 1;
  }

  static int makeGradient(lua_State *L, bool radial, int baseArg) {
    void *mem = lua_newuserdatauv(L, sizeof(LuaGradientDef), 0);
    auto *g = new (mem) LuaGradientDef();
    g->radial = radial;
    g->x0 = (float)luaL_checknumber(L, baseArg);
    g->y0 = (float)luaL_checknumber(L, baseArg + 1);
    g->x1 = (float)luaL_checknumber(L, baseArg + 2);
    g->y1 = (float)luaL_checknumber(L, baseArg + 3);
    readGradStops(L, baseArg + 4, g);
    luaL_setmetatable(L, kGradMT);
    return 1;
  }
  static int l_canvas_linearGradient(lua_State *L) { return makeGradient(L, false, 1); }
  static int l_canvas_radialGradient(lua_State *L) { return makeGradient(L, true, 1); }

  // ---- ctx:* drawing methods ----
  static int l_ctx_linearGradient(lua_State *L) { return makeGradient(L, false, 2); }
  static int l_ctx_radialGradient(lua_State *L) { return makeGradient(L, true, 2); }
  static int l_ctx_save(lua_State *L) {
    auto *self = getHost(L);
    if (self && self->activeTarget && self->transformStack.size() < kMaxTransformDepth) {
      D2D1_MATRIX_3X2_F cur;
      self->activeTarget->GetTransform(&cur);
      self->transformStack.push_back(cur);
    }
    return 0;
  }
  static int l_ctx_restore(lua_State *L) {
    auto *self = getHost(L);
    if (self && self->activeTarget && !self->transformStack.empty()) {
      self->activeTarget->SetTransform(self->transformStack.back());
      self->transformStack.pop_back();
    }
    return 0;
  }
  static int l_ctx_translate(lua_State *L) {
    auto *self = getHost(L);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    if (self && self->activeTarget) {
      D2D1_MATRIX_3X2_F cur;
      self->activeTarget->GetTransform(&cur);
      self->activeTarget->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * cur);
    }
    return 0;
  }
  static int l_ctx_rotate(lua_State *L) {
    auto *self = getHost(L);
    float rad = (float)luaL_checknumber(L, 2);
    if (self && self->activeTarget) {
      D2D1_MATRIX_3X2_F cur;
      self->activeTarget->GetTransform(&cur);
      self->activeTarget->SetTransform(D2D1::Matrix3x2F::Rotation(rad * 57.2957795f) * cur);
    }
    return 0;
  }
  static int l_ctx_scale(lua_State *L) {
    auto *self = getHost(L);
    float sx = (float)luaL_checknumber(L, 2), sy = (float)luaL_optnumber(L, 3, sx);
    if (self && self->activeTarget) {
      D2D1_MATRIX_3X2_F cur;
      self->activeTarget->GetTransform(&cur);
      self->activeTarget->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * cur);
    }
    return 0;
  }
  static int l_ctx_setMatrix(lua_State *L) {
    auto *self = getHost(L);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    float angle = (float)luaL_checknumber(L, 4);
    float sx = (float)luaL_optnumber(L, 5, 1.0), sy = (float)luaL_optnumber(L, 6, sx);
    if (self && self->activeTarget) {
      float c = std::cos(angle), s = std::sin(angle);
      D2D1_MATRIX_3X2_F m = {c * sx, s * sx, -s * sy, c * sy, x, y};
      self->activeTarget->SetTransform(m * self->baseTransform);
    }
    return 0;
  }
  static int l_ctx_resetTransform(lua_State *L) {
    auto *self = getHost(L);
    if (self && self->activeTarget)
      self->activeTarget->SetTransform(self->baseTransform);
    return 0;
  }
  static int l_ctx_clipRect(lua_State *L) {
    auto *self = getHost(L);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    float w = (float)luaL_checknumber(L, 4), h = (float)luaL_checknumber(L, 5);
    if (self && self->activeTarget && self->clipDepth < 8) {
      self->activeTarget->PushAxisAlignedClip(D2D1::RectF(x, y, x + w, y + h), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
      ++self->clipDepth;
    }
    return 0;
  }
  static int l_ctx_popClip(lua_State *L) {
    auto *self = getHost(L);
    if (self && self->activeTarget && self->clipDepth > 0) {
      self->activeTarget->PopAxisAlignedClip();
      --self->clipDepth;
    }
    return 0;
  }
  static int l_ctx_fillRect(lua_State *L) {
    auto *self = getHost(L);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    float w = (float)luaL_checknumber(L, 4), h = (float)luaL_checknumber(L, 5);
    float op = (float)luaL_optnumber(L, 7, 1.0);
    if (!self || !self->canDraw()) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 6, op, rel)) {
      self->activeTarget->FillRectangle(D2D1::RectF(x, y, x + w, y + h), b);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_fillRoundedRect(lua_State *L) {
    auto *self = getHost(L);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    float w = (float)luaL_checknumber(L, 4), h = (float)luaL_checknumber(L, 5);
    float r = (float)luaL_checknumber(L, 6);
    float op = (float)luaL_optnumber(L, 8, 1.0);
    if (!self || !self->canDraw()) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 7, op, rel)) {
      self->activeTarget->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), b);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_strokeRoundedRect(lua_State *L) {
    auto *self = getHost(L);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    float w = (float)luaL_checknumber(L, 4), h = (float)luaL_checknumber(L, 5);
    float r = (float)luaL_checknumber(L, 6);
    float sw = (float)luaL_optnumber(L, 8, 1.0);
    float op = (float)luaL_optnumber(L, 9, 1.0);
    if (!self || !self->canDraw()) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 7, op, rel)) {
      self->activeTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), b, sw);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_fillEllipse(lua_State *L) {
    auto *self = getHost(L);
    float cx = (float)luaL_checknumber(L, 2), cy = (float)luaL_checknumber(L, 3);
    float rx = (float)luaL_checknumber(L, 4), ry = (float)luaL_checknumber(L, 5);
    float op = (float)luaL_optnumber(L, 7, 1.0);
    if (!self || !self->canDraw()) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 6, op, rel)) {
      self->activeTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_strokeEllipse(lua_State *L) {
    auto *self = getHost(L);
    float cx = (float)luaL_checknumber(L, 2), cy = (float)luaL_checknumber(L, 3);
    float rx = (float)luaL_checknumber(L, 4), ry = (float)luaL_checknumber(L, 5);
    float sw = (float)luaL_optnumber(L, 7, 1.0);
    float op = (float)luaL_optnumber(L, 8, 1.0);
    if (!self || !self->canDraw()) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 6, op, rel)) {
      self->activeTarget->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b, sw);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_drawLine(lua_State *L) {
    auto *self = getHost(L);
    float x0 = (float)luaL_checknumber(L, 2), y0 = (float)luaL_checknumber(L, 3);
    float x1 = (float)luaL_checknumber(L, 4), y1 = (float)luaL_checknumber(L, 5);
    float sw = (float)luaL_optnumber(L, 7, 1.0);
    float op = (float)luaL_optnumber(L, 8, 1.0);
    if (!self || !self->canDraw()) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 6, op, rel)) {
      self->activeTarget->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), b, sw);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_fillPath(lua_State *L) {
    auto *self = getHost(L);
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 2, kPathMT));
    float op = (float)luaL_optnumber(L, 4, 1.0);
    if (!self || !self->canDraw() || !self->activeFactory) return 0;
    auto *geo = p->ensureGeometry(self->activeFactory);
    if (!geo) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 3, op, rel)) {
      self->activeTarget->FillGeometry(geo, b);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_strokePath(lua_State *L) {
    auto *self = getHost(L);
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 2, kPathMT));
    float sw = (float)luaL_optnumber(L, 4, 1.0);
    float op = (float)luaL_optnumber(L, 5, 1.0);
    if (!self || !self->canDraw() || !self->activeFactory) return 0;
    auto *geo = p->ensureGeometry(self->activeFactory);
    if (!geo) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 3, op, rel)) {
      self->activeTarget->DrawGeometry(geo, b, sw);
      if (rel) b->Release();
    }
    return 0;
  }
  IDWriteTextLayout *ensureTextLayout(const char *utf8, size_t len, float pxSize, bool mono) {
    if (!activeDWrite || !utf8 || len == 0) return nullptr;
    int qSize = std::clamp(static_cast<int>(std::round(pxSize * 2.f)), 10, 160);
    textKeyScratch.clear();
    textKeyScratch.push_back(mono ? 'M' : 'P');
    textKeyScratch.push_back(static_cast<char>(qSize & 0xFF));
    textKeyScratch.push_back(':');
    textKeyScratch.append(utf8, len);
    auto it = textLayoutCache.find(textKeyScratch);
    if (it != textLayoutCache.end()) return it->second;
    if (textLayoutCache.size() >= 256) {
      for (auto &kv : textLayoutCache)
        if (kv.second) kv.second->Release();
      textLayoutCache.clear();
    }
    auto *fmt = ensureTextFormat(pxSize, mono);
    if (!fmt) return nullptr;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, static_cast<int>(len), nullptr, 0);
    if (wlen <= 0) return nullptr;
    std::wstring wtext(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, static_cast<int>(len), wtext.data(), wlen);
    IDWriteTextLayout *layout = nullptr;
    const float maxW = std::max(pxSize * 2.f, pxSize * static_cast<float>(wlen) * 2.f + 32.f);
    if (FAILED(activeDWrite->CreateTextLayout(wtext.data(), static_cast<UINT32>(wtext.size()),
            fmt, maxW, pxSize * 2.f, &layout)) || !layout)
      return nullptr;
    textLayoutCache.emplace(textKeyScratch, layout);
    return layout;
  }

  static int l_ctx_drawText(lua_State *L) {
    auto *self = getHost(L);
    size_t len = 0;
    const char *utf8 = luaL_checklstring(L, 2, &len);
    float x = (float)luaL_checknumber(L, 3), y = (float)luaL_checknumber(L, 4);
    float size = (float)luaL_checknumber(L, 5);
    float op = (float)luaL_optnumber(L, 7, 1.0);
    bool mono = lua_toboolean(L, 8) != 0;
    if (!self || !self->canDraw() || !utf8 || len == 0 || len > 128) return 0;
    auto *layout = self->ensureTextLayout(utf8, len, size, mono);
    if (!layout) return 0;
    bool rel = false;
    if (auto *b = self->resolveBrush(L, 6, op, rel)) {
      self->activeTarget->DrawTextLayout(D2D1::Point2F(x, y), layout, b);
      if (rel) b->Release();
    }
    return 0;
  }
  static int l_ctx_drawImage(lua_State *L) {
    auto *self = getHost(L);
    const char *name = luaL_checkstring(L, 2);
    float x = (float)luaL_checknumber(L, 3), y = (float)luaL_checknumber(L, 4);
    float w = (float)luaL_checknumber(L, 5), h = (float)luaL_checknumber(L, 6);
    float op = (float)luaL_optnumber(L, 7, 1.0);
    if (!self || !self->canDraw() || !name) return 0;
    auto *bmp = self->ensureBitmap(name);
    if (!bmp) return 0;
    float a = std::clamp(op * self->activeCtx.alpha, 0.f, 1.f);
    if (a > 0.001f)
      self->activeTarget->DrawBitmap(bmp, D2D1::RectF(x, y, x + w, y + h), a);
    return 0;
  }

  void registerMetatables() {
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, "finput_host");

    luaL_newmetatable(L, kPathMT);
    lua_pushcfunction(L, l_path_gc); lua_setfield(L, -2, "__gc");
    lua_newtable(L);
    lua_pushcfunction(L, l_path_moveTo); lua_setfield(L, -2, "moveTo");
    lua_pushcfunction(L, l_path_lineTo); lua_setfield(L, -2, "lineTo");
    lua_pushcfunction(L, l_path_cubicTo); lua_setfield(L, -2, "cubicTo");
    lua_pushcfunction(L, l_path_quadTo); lua_setfield(L, -2, "quadTo");
    lua_pushcfunction(L, l_path_close); lua_setfield(L, -2, "close");
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    luaL_newmetatable(L, kGradMT);
    lua_pushcfunction(L, l_grad_gc); lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);

    luaL_newmetatable(L, kCtxMT);
    lua_newtable(L);
    static constexpr luaL_Reg kCtxFuncs[] = {
        {"linearGradient", l_ctx_linearGradient},
        {"radialGradient", l_ctx_radialGradient},
        {"save", l_ctx_save},
        {"restore", l_ctx_restore},
        {"translate", l_ctx_translate},
        {"rotate", l_ctx_rotate},
        {"scale", l_ctx_scale},
        {"setMatrix", l_ctx_setMatrix},
        {"resetTransform", l_ctx_resetTransform},
        {"clipRect", l_ctx_clipRect},
        {"popClip", l_ctx_popClip},
        {"fillRect", l_ctx_fillRect},
        {"fillRoundedRect", l_ctx_fillRoundedRect},
        {"strokeRoundedRect", l_ctx_strokeRoundedRect},
        {"fillEllipse", l_ctx_fillEllipse},
        {"strokeEllipse", l_ctx_strokeEllipse},
        {"drawLine", l_ctx_drawLine},
        {"fillPath", l_ctx_fillPath},
        {"strokePath", l_ctx_strokePath},
        {"drawText", l_ctx_drawText},
        {"drawImage", l_ctx_drawImage},
        {nullptr, nullptr}
    };
    luaL_setfuncs(L, kCtxFuncs, 0);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
  }

  void registerCanvasModule() {
    lua_newtable(L);
    lua_pushcfunction(L, l_path_new); lua_setfield(L, -2, "path");
    lua_pushcfunction(L, l_canvas_linearGradient); lua_setfield(L, -2, "linearGradient");
    lua_pushcfunction(L, l_canvas_radialGradient); lua_setfield(L, -2, "radialGradient");
    lua_pushcfunction(L, l_hash); lua_setfield(L, -2, "hash");
    lua_pushcfunction(L, l_smoothstep); lua_setfield(L, -2, "smoothstep");
    lua_pushcfunction(L, l_clamp); lua_setfield(L, -2, "clamp");
    lua_pushcfunction(L, l_mix); lua_setfield(L, -2, "mix");
    lua_setglobal(L, "canvas");
  }

  void initCachedContextTables() {
    auto buildColorTable = [&](const std::map<std::string, std::string> &cmap) -> int {
      lua_createtable(L, 0, static_cast<int>(cmap.size()));
      for (const auto &kv : cmap) {
        lua_pushlstring(L, kv.second.data(), kv.second.size());
        lua_setfield(L, -2, kv.first.c_str());
      }
      return luaL_ref(L, LUA_REGISTRYINDEX);
    };
    darkColorsRef = buildColorTable(savedDarkColors);
    lightColorsRef = buildColorTable(savedLightColors);

    lua_createtable(L, 0, static_cast<int>(savedOptions.size()));
    for (const auto &kv : savedOptions) {
      if (kv.second == "true" || kv.second == "True") {
        lua_pushboolean(L, 1);
      } else if (kv.second == "false" || kv.second == "False") {
        lua_pushboolean(L, 0);
      } else {
        char *end = nullptr;
        double num = std::strtod(kv.second.c_str(), &end);
        if (end && *end == '\0' && end != kv.second.c_str() && std::isfinite(num))
          lua_pushnumber(L, num);
        else
          lua_pushlstring(L, kv.second.data(), kv.second.size());
      }
      lua_setfield(L, -2, kv.first.c_str());
    }
    optionsRef = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_createtable(L, 0, 20);
    luaL_setmetatable(L, kCtxMT);
    ctxRef = luaL_ref(L, LUA_REGISTRYINDEX);
  }

  void pushDrawContext() {
    if (ctxRef == LUA_NOREF)
      initCachedContextTables();
    lua_rawgeti(L, LUA_REGISTRYINDEX, ctxRef);
    lua_pushnumber(L, activeCtx.width); lua_setfield(L, -2, "width");
    lua_pushnumber(L, activeCtx.height); lua_setfield(L, -2, "height");
    lua_pushnumber(L, activeCtx.scale); lua_setfield(L, -2, "scale");
    lua_pushnumber(L, activeCtx.time); lua_setfield(L, -2, "time");
    lua_pushnumber(L, activeCtx.alpha); lua_setfield(L, -2, "alpha");
    lua_pushboolean(L, activeCtx.dark ? 1 : 0); lua_setfield(L, -2, "dark");
    lua_pushlstring(L, activeCtx.layer.data(), activeCtx.layer.size()); lua_setfield(L, -2, "layer");
    lua_pushlstring(L, activeCtx.lang.data(), activeCtx.lang.size()); lua_setfield(L, -2, "lang");
    lua_pushnumber(L, activeCtx.typingPulse); lua_setfield(L, -2, "typingPulse");
    lua_pushnumber(L, activeCtx.selectionPulse); lua_setfield(L, -2, "selectionPulse");
    lua_pushnumber(L, activeCtx.voiceRms); lua_setfield(L, -2, "voiceRms");
    const float cw = activeCtx.cardWidth > 0.f ? activeCtx.cardWidth : activeCtx.width;
    const float ch = activeCtx.cardHeight > 0.f ? activeCtx.cardHeight : activeCtx.height;
    lua_pushnumber(L, activeCtx.cardX); lua_setfield(L, -2, "cardX");
    lua_pushnumber(L, activeCtx.cardY); lua_setfield(L, -2, "cardY");
    lua_pushnumber(L, cw); lua_setfield(L, -2, "cardWidth");
    lua_pushnumber(L, ch); lua_setfield(L, -2, "cardHeight");
    lua_pushnumber(L, activeCtx.cornerRadius); lua_setfield(L, -2, "cornerRadius");

    lua_rawgeti(L, LUA_REGISTRYINDEX, activeCtx.dark ? darkColorsRef : lightColorsRef);
    lua_setfield(L, -2, "colors");

    lua_rawgeti(L, LUA_REGISTRYINDEX, optionsRef);
    lua_setfield(L, -2, "options");
  }
};

} // namespace finputTheme
