// Thin C-ABI DLL exposing Finput's native ThemeRuntime (shader VM + Lua 5.4 D2D canvas)
// to Finput.Settings.exe (C# WPF) so Settings renders 100% pixel-identically
// to CandidateWindow and VoiceOverlayWindow with zero duplicated rendering code.
#include "theme_runtime.hpp"
#include <cstring>

namespace {

void copyStr(const std::string &src, char *buf, int cap) {
  if (!buf || cap <= 0) return;
  const size_t n = std::min(src.size(), static_cast<size_t>(cap - 1));
  if (n > 0) memcpy(buf, src.data(), n);
  buf[n] = '\0';
}

struct DibSlot {
  HDC memDc = nullptr;
  HBITMAP dib = nullptr;
  HGDIOBJ oldBmp = nullptr;
  void *dibBits = nullptr;
  int w = 0, h = 0;
  bool dirty = false;

  void release() {
    if (memDc && oldBmp) { SelectObject(memDc, oldBmp); oldBmp = nullptr; }
    if (dib) { DeleteObject(dib); dib = nullptr; dibBits = nullptr; }
    if (memDc) { DeleteDC(memDc); memDc = nullptr; }
    w = h = 0;
    dirty = false;
  }

  bool ensure(int reqW, int reqH) {
    if (memDc && dib && w == reqW && h == reqH) return true;
    release();
    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    memDc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!memDc) return false;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = reqW;
    bmi.bmiHeader.biHeight = -reqH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    if (!dib || !dibBits) { release(); return false; }
    oldBmp = SelectObject(memDc, dib);
    memset(dibBits, 0, static_cast<size_t>(reqW) * static_cast<size_t>(reqH) * sizeof(uint32_t));
    w = reqW;
    h = reqH;
    dirty = false;
    return true;
  }
};

struct ThemeDllHandle {
  finputTheme::ThemeRuntime runtime;
  // Lazy offscreen D2D1 DCRenderTarget for rendering Lua overlays directly into WPF WriteableBitmap
  ID2D1Factory *d2dFactory = nullptr;
  IDWriteFactory *dwriteFactory = nullptr;
  ID2D1DCRenderTarget *dcTarget = nullptr;
  ID2D1SolidColorBrush *brush = nullptr;
  // Multi-slot DIB cache prevents reallocating GDI DIBs every frame when multiple
  // overlay layers (e.g. window + foreground preview) render at different sizes.
  static constexpr int kDibSlots = 4;
  DibSlot dibs[kDibSlots];
  int nextEvictSlot = 0;

  ~ThemeDllHandle() {
    runtime.releaseDeviceResources();
    for (auto &s : dibs) s.release();
    if (brush) brush->Release();
    if (dcTarget) dcTarget->Release();
    if (dwriteFactory) dwriteFactory->Release();
    if (d2dFactory) d2dFactory->Release();
  }

  DibSlot *ensureD2D(int w, int h) {
    if (!d2dFactory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory)))
      return nullptr;
    if (!dwriteFactory && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown **>(&dwriteFactory))))
      return nullptr;
    if (!dcTarget) {
      auto props = D2D1::RenderTargetProperties(
          D2D1_RENDER_TARGET_TYPE_DEFAULT,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
          96.f, 96.f);
      if (FAILED(d2dFactory->CreateDCRenderTarget(&props, &dcTarget)))
        return nullptr;
      if (FAILED(dcTarget->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush)))
        return nullptr;
    }
    for (auto &s : dibs) {
      if (s.memDc && s.dib && s.w == w && s.h == h)
        return &s;
    }
    for (auto &s : dibs) {
      if (!s.dib)
        return s.ensure(w, h) ? &s : nullptr;
    }
    DibSlot &victim = dibs[nextEvictSlot % kDibSlots];
    nextEvictSlot = (nextEvictSlot + 1) % kDibSlots;
    return victim.ensure(w, h) ? &victim : nullptr;
  }
};

} // namespace

extern "C" {

__declspec(dllexport) int __stdcall finput_theme_validate(
    const uint8_t *data, int len, char *errBuf, int errCap) {
  if (errBuf && errCap > 0) errBuf[0] = '\0';
  if (!data || len <= 0) {
    copyStr("Empty theme pack", errBuf, errCap);
    return 0;
  }
  std::string err;
  if (!finputTheme::ThemeRuntime::validatePackBytes(data, static_cast<size_t>(len), err)) {
    copyStr(err, errBuf, errCap);
    return 0;
  }
  return 1;
}

__declspec(dllexport) void *__stdcall finput_theme_create(
    const uint8_t *data, int len, char *errBuf, int errCap) {
  if (errBuf && errCap > 0) errBuf[0] = '\0';
  if (!data || len <= 0) return nullptr;
  auto pack = finputTheme::parseThemePack(data, static_cast<size_t>(len));
  if (!pack.valid) {
    copyStr("Invalid theme pack", errBuf, errCap);
    return nullptr;
  }
  auto *h = new ThemeDllHandle();
  h->runtime.loadPack(pack);
  if (!h->runtime.error().empty()) copyStr(h->runtime.error(), errBuf, errCap);
  return h;
}

__declspec(dllexport) void __stdcall finput_theme_destroy(void *handle) {
  delete static_cast<ThemeDllHandle *>(handle);
}

__declspec(dllexport) int __stdcall finput_theme_has_surface(void *handle) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  return (h && h->runtime.hasActiveSurfaceShader()) ? 1 : 0;
}

__declspec(dllexport) int __stdcall finput_theme_has_overlay(void *handle, const char *layer) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  return (h && h->runtime.hasActiveOverlay(layer ? layer : "")) ? 1 : 0;
}

__declspec(dllexport) int __stdcall finput_theme_surface_fps(void *handle) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  return h ? h->runtime.surfaceFps() : 30;
}

__declspec(dllexport) int __stdcall finput_theme_overlay_fps(void *handle) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  return h ? h->runtime.overlayFps() : 30;
}

__declspec(dllexport) float __stdcall finput_theme_overhang_height(void *handle) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  return h ? h->runtime.overhangHeight() : 0.f;
}

__declspec(dllexport) int __stdcall finput_theme_render_surface(
    void *handle, uint32_t *bgra, int width, int height,
    float time, int dark, float sheen, int useCanvasGradient) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  if (!h || !bgra || width <= 0 || height <= 0 || width > 512 || height > 512)
    return 0;
  return h->runtime.renderSurface(bgra, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                                  time, dark != 0, sheen, useCanvasGradient != 0) ? 1 : 0;
}

// Return codes: 0 = error/inactive, 1 = rendered new pixels into bgra, 2 = succeeded with zero draw calls (bgra untouched).
__declspec(dllexport) int __stdcall finput_theme_render_overlay_ex(
    void *handle, uint32_t *bgra, int width, int height, float dpiScale,
    float time, int dark, float alpha, const char *layer, const char *lang,
    float typingPulse, float voiceRms,
    float cardX, float cardY, float cardW, float cardH, float cornerRadius) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  if (!h || !bgra || width <= 0 || height <= 0 || width > 2048 || height > 2048)
    return 0;
  std::string layerStr = layer ? layer : "foreground";
  if (!h->runtime.hasActiveOverlay(layerStr))
    return 0;
  DibSlot *slot = h->ensureD2D(width, height);
  if (!slot)
    return 0;

  RECT rc{0, 0, width, height};
  if (FAILED(h->dcTarget->BindDC(slot->memDc, &rc)))
    return 0;
  h->dcTarget->BeginDraw();
  h->dcTarget->SetTransform(D2D1::Matrix3x2F::Identity());
  if (slot->dirty)
    h->dcTarget->Clear(D2D1::ColorF(0, 0, 0, 0));

  finputTheme::OverlayDrawContext ctx;
  ctx.scale = dpiScale > 0.1f ? dpiScale : 1.f;
  ctx.width = static_cast<float>(width) / ctx.scale;
  ctx.height = static_cast<float>(height) / ctx.scale;
  ctx.time = time;
  ctx.alpha = alpha;
  ctx.dark = dark != 0;
  ctx.layer = layerStr;
  ctx.lang = lang ? lang : "zh";
  ctx.typingPulse = typingPulse;
  ctx.voiceRms = voiceRms;
  ctx.cardX = cardX;
  ctx.cardY = cardY;
  ctx.cardWidth = cardW > 0.f ? cardW : ctx.width;
  ctx.cardHeight = cardH > 0.f ? cardH : ctx.height;
  ctx.cornerRadius = cornerRadius;

  int drawCalls = 0;
  bool drew = h->runtime.renderOverlay(h->d2dFactory, h->dcTarget, h->dwriteFactory, h->brush, ctx, &drawCalls);
  HRESULT hr = h->dcTarget->EndDraw();
  if (hr == D2DERR_RECREATE_TARGET) {
    h->runtime.releaseDeviceResources();
    if (h->brush) { h->brush->Release(); h->brush = nullptr; }
    if (h->dcTarget) { h->dcTarget->Release(); h->dcTarget = nullptr; }
    return 0;
  }
  if (!drew) return 0;
  if (drawCalls == 0) {
    slot->dirty = false;
    return 2;
  }
  slot->dirty = true;
  memcpy(bgra, slot->dibBits, static_cast<size_t>(width) * static_cast<size_t>(height) * sizeof(uint32_t));
  return 1;
}

__declspec(dllexport) int __stdcall finput_theme_render_overlay(
    void *handle, uint32_t *bgra, int width, int height, float dpiScale,
    float time, int dark, float alpha, const char *layer, const char *lang,
    float typingPulse, float voiceRms) {
  return finput_theme_render_overlay_ex(handle, bgra, width, height, dpiScale,
      time, dark, alpha, layer, lang, typingPulse, voiceRms, 0.f, 0.f, 0.f, 0.f, 0.f);
}

__declspec(dllexport) int __stdcall finput_theme_last_error(
    void *handle, char *errBuf, int errCap) {
  auto *h = static_cast<ThemeDllHandle *>(handle);
  if (!h || h->runtime.error().empty()) {
    if (errBuf && errCap > 0) errBuf[0] = '\0';
    return 0;
  }
  copyStr(h->runtime.error(), errBuf, errCap);
  return 1;
}

} // extern "C"
