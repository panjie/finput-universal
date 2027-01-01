#pragma once
#include "popup.hpp"
#include "voice/overlay_spec.hpp"
#include "voice_audio.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace voice {

/// Opt the current process into Per-Monitor V2 DPI awareness so layered
/// overlays render at native physical pixels rather than being bitmap-scaled.
inline void enablePerMonitorV2Dpi() {
  using SetCtxFn = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
  if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
    if (auto setCtx = reinterpret_cast<SetCtxFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"))) {
      if (setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return;
    }
  }
  using SetAwarenessFn = HRESULT(WINAPI *)(int);
  if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    auto setAwareness = reinterpret_cast<SetAwarenessFn>(
        GetProcAddress(shcore, "SetProcessDpiAwareness"));
    if (setAwareness && SUCCEEDED(setAwareness(2))) {
      FreeLibrary(shcore);
      return;
    }
    FreeLibrary(shcore);
  }
  SetProcessDPIAware();
}

enum class VoiceOverlayState {
  Hidden,
  Loading,
  RecordingHold,
  RecordingToggle,
  Transcribing,
  Preview,
  Notice
};

class VoiceOverlayWindow {
  using Spec = finput::voice::OverlaySpec;
  static constexpr UINT_PTR kAnimTimerId = 1;
  static constexpr UINT_PTR kAutoHideTimerId = 2;
  static constexpr UINT kAnimIntervalMs = static_cast<UINT>(Spec::kAnimIntervalMs);
  static constexpr UINT32 kSurfaceWidth = 144, kSurfaceHeight = 40;

  Ptr<ID2D1Factory> drawing;
  Ptr<IDWriteFactory> writing;
  Ptr<ID2D1DCRenderTarget> target;
  Ptr<ID2D1SolidColorBrush> brush;
  Ptr<ID2D1Bitmap> surfaceBitmap;
  Ptr<ID2D1Layer> pillLayer;
  Ptr<ID2D1RoundedRectangleGeometry> pillClip;
  Ptr<IDWriteTextFormat> textFormat;
  Ptr<IDWriteTextFormat> badgeFormat;
  Ptr<IDWriteRenderingParams> textParams;

  HWND window = nullptr;
  HBITMAP dib = nullptr;
  HGDIOBJ oldBitmap = nullptr;
  void *dibBits = nullptr;
  HDC memDc = nullptr;
  int dibWidth = 0, dibHeight = 0;

  UINT cachedDpi = 0;
  std::wstring fontName = defaultCandidateFont;
  UINT darkMode = 2;
  bool systemDark = false, systemDarkLoaded = false;
  CandidatePalette lightColors = defaultCandidatePalette(false);
  CandidatePalette darkColors = defaultCandidatePalette(true);
  COLORREF lightAccentColor = lightColors.mark;
  COLORREF darkAccentColor = darkColors.mark;
  bool hasSurface = false;
  std::vector<COLORREF> lightWaves, darkWaves;
  std::vector<uint32_t> surfacePixels;
  ULONGLONG surfaceStartTick = 0;
  finputTheme::ThemeRuntime themeRuntime;
  std::wstring position = L"bottom";
  std::wstring languageBadge = L"自动";
  bool japaneseUi = false;

  VoiceOverlayState state = VoiceOverlayState::Hidden;
  VoiceOverlayState renderState = VoiceOverlayState::Hidden;
  std::wstring messageText;
  std::array<float, kSpectrumBands> targetLevels{};
  std::array<float, kSpectrumBands> displayLevels{};
  float targetRms = 0.0f;
  float displayRms = 0.0f;

  ULONGLONG stateStartTick = 0;
  ULONGLONG recordStartTick = 0;
  ULONGLONG readyBurstTick = 0;
  ULONGLONG fadeStartTick = 0;
  ULONGLONG lastTopmostTick = 0;
  bool fadingOut = false;
  bool timerActive = false;
  bool needsTopmost = false;
  bool rendering = false;
  bool dpiChangedDuringRender = false;
  HWND unpassableForeground = nullptr;

  static D2D1_COLOR_F colorWithAlpha(COLORREF rgb, float alpha) {
    return D2D1::ColorF(GetRValue(rgb) / 255.f, GetGValue(rgb) / 255.f,
                        GetBValue(rgb) / 255.f, std::clamp(alpha, 0.f, 1.f));
  }

  static D2D1_COLOR_F lerpColor(const D2D1_COLOR_F &a, const D2D1_COLOR_F &b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                        a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
  }

  static float easeOutCubic(float t) {
    return Spec::easeOutCubic(t);
  }

  bool isDarkTheme() {
    if (darkMode == 1)
      return true;
    if (darkMode == 0)
      return false;
    if (!systemDarkLoaded) {
      DWORD light = 1, size = sizeof(light);
      systemDark = RegGetValueW(
                       HKEY_CURRENT_USER,
                       L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                       L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) ==
                   ERROR_SUCCESS &&
                   light == 0;
      systemDarkLoaded = true;
    }
    return systemDark;
  }

  bool ensureFactories() {
    if (!drawing && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, drawing.out())))
      return false;
    if (!writing && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                               reinterpret_cast<IUnknown **>(writing.out()))))
      return false;
    if (!textParams) {
      writing->CreateCustomRenderingParams(
          1.8f, 0.0f, 0.0f, DWRITE_PIXEL_GEOMETRY_FLAT,
          DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, textParams.out());
    }
    return true;
  }

  bool ensureFormats(UINT dpi) {
    if (!ensureFactories())
      return false;
    if (!dpi)
      dpi = 96;
    if (cachedDpi == dpi && textFormat && badgeFormat)
      return true;
    cachedDpi = dpi;
    const float scale = static_cast<float>(dpi) / 96.f;
    const wchar_t *face = fontName.empty() ? defaultCandidateFont : fontName.c_str();
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    if (fontName == defaultCandidateFont) {
      face = L"Noto Sans SC";
      weight = DWRITE_FONT_WEIGHT_LIGHT;
    } else if (fontName == L"Noto Sans SC Medium") {
      face = L"Noto Sans SC";
      weight = DWRITE_FONT_WEIGHT_MEDIUM;
    }

    auto makeFmt = [&](float px, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align,
                       Ptr<IDWriteTextFormat> &out) -> bool {
      Ptr<IDWriteTextFormat> fmt;
      if (FAILED(writing->CreateTextFormat(face, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, px, L"", fmt.out()))) {
        if (FAILED(writing->CreateTextFormat(L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, px, L"", fmt.out())))
          return false;
      }
      fmt->SetTextAlignment(align);
      fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      Ptr<IDWriteInlineObject> ellipsis;
      if (SUCCEEDED(writing->CreateEllipsisTrimmingSign(fmt, ellipsis.out()))) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt->SetTrimming(&trim, ellipsis);
      }
      out.keep(fmt);
      return true;
    };

    if (!makeFmt(13.5f * scale, weight, DWRITE_TEXT_ALIGNMENT_LEADING, textFormat) ||
        !makeFmt(11.5f * scale, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
                 badgeFormat)) {
      return false;
    }
    return true;
  }

  bool ensureTarget() {
    if (!ensureFactories())
      return false;
    if (!target) {
      auto props = D2D1::RenderTargetProperties(
          D2D1_RENDER_TARGET_TYPE_DEFAULT,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (FAILED(drawing->CreateDCRenderTarget(&props, target.out())))
        return false;
      surfaceBitmap.reset();
      pillLayer.reset();
    }
    if (!brush && FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0u), brush.out()))) {
      surfaceBitmap.reset();
      pillLayer.reset();
      target.reset();
      return false;
    }
    return true;
  }

  bool drawSurfaceBackground(const D2D1_ROUNDED_RECT &pillRect, bool dark, float alpha,
                             ULONGLONG now) {
    if (!pillLayer && FAILED(target->CreateLayer(nullptr, pillLayer.out())))
      return false;
    if (pillClip) {
      D2D1_ROUNDED_RECT old{};
      pillClip->GetRoundedRect(&old);
      if (old.rect.left != pillRect.rect.left || old.rect.top != pillRect.rect.top ||
          old.rect.right != pillRect.rect.right || old.rect.bottom != pillRect.rect.bottom ||
          old.radiusX != pillRect.radiusX)
        pillClip.reset();
    }
    if (!pillClip && FAILED(drawing->CreateRoundedRectangleGeometry(pillRect, pillClip.out())))
      return false;
    if (!surfaceBitmap) {
      const auto props = D2D1::BitmapProperties(
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
      if (FAILED(target->CreateBitmap(D2D1::SizeU(kSurfaceWidth, kSurfaceHeight), props,
                                      surfaceBitmap.out())))
        return false;
    }

    if (!surfaceStartTick)
      surfaceStartTick = now;
    const float t = static_cast<float>((now - surfaceStartTick) % 3600000ULL) * 0.001f;
    surfacePixels.resize(kSurfaceWidth * kSurfaceHeight);
    if (!themeRuntime.hasActiveSurfaceShader() ||
        !themeRuntime.renderSurface(surfacePixels.data(), kSurfaceWidth, kSurfaceHeight, t, dark, 0.72f, false)) {
      return false;
    }
    if (FAILED(surfaceBitmap->CopyFromMemory(nullptr, surfacePixels.data(),
                                             kSurfaceWidth * sizeof(uint32_t))))
      return false;

    target->PushLayer(D2D1::LayerParameters(pillRect.rect, pillClip), pillLayer);
    target->DrawBitmap(surfaceBitmap, pillRect.rect, alpha * (dark ? 0.96f : 0.98f),
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    target->PopLayer();
    return true;
  }

  bool ensureDib(int width, int height) {
    if (width <= 0 || height <= 0)
      return false;
    if (memDc && dib && dibWidth == width && dibHeight == height)
      return true;
    releaseDib();
    HDC screen = GetDC(nullptr);
    if (!screen)
      return false;
    memDc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!memDc)
      return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // Top-down ARGB DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    if (!dib || !dibBits) {
      releaseDib();
      return false;
    }
    oldBitmap = SelectObject(memDc, dib);
    if (!oldBitmap || oldBitmap == HGDI_ERROR) {
      oldBitmap = nullptr;
      releaseDib();
      return false;
    }
    dibWidth = width;
    dibHeight = height;
    return true;
  }

  void releaseDib() {
    if (memDc && oldBitmap) {
      SelectObject(memDc, oldBitmap);
      oldBitmap = nullptr;
    }
    if (dib) {
      DeleteObject(dib);
      dib = nullptr;
      dibBits = nullptr;
    }
    if (memDc) {
      DeleteDC(memDc);
      memDc = nullptr;
    }
    oldBitmap = nullptr;
    dibWidth = 0;
    dibHeight = 0;
  }

  bool ensureWindow() {
    if (window)
      return true;
    const wchar_t *cls = L"Finput.VoiceOverlay";
    WNDCLASSW wc{};
    if (!GetClassInfoW(GetModuleHandleW(nullptr), cls, &wc)) {
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.lpfnWndProc = proc;
      wc.lpszClassName = cls;
      RegisterClassW(&wc);
    }
    window = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        cls, nullptr, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    return window != nullptr;
  }

  void resetRenderResources() {
    themeRuntime.releaseDeviceResources();
    surfaceBitmap.reset();
    pillLayer.reset();
    target.reset();
    brush.reset();
  }

  static bool isWindowAbove(HWND candidate, HWND targetWnd) {
    if (!candidate || !targetWnd || candidate == targetWnd)
      return false;
    HWND cur = GetWindow(targetWnd, GW_HWNDPREV);
    for (int steps = 0; cur && steps < 512; ++steps, cur = GetWindow(cur, GW_HWNDPREV)) {
      if (cur == candidate)
        return true;
    }
    return false;
  }

  void ensureTopmost(bool showNow) {
    if (!window)
      return;
    HWND fg = GetForegroundWindow();
    HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    if (!fgRoot)
      fgRoot = fg;
    if (fgRoot != unpassableForeground)
      unpassableForeground = nullptr;

    const bool lostTopmost =
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;
    const bool behindForeground =
        fgRoot && fgRoot != window && fgRoot != unpassableForeground &&
        isWindowAbove(fgRoot, window);
    if (!showNow && !needsTopmost && !lostTopmost && !behindForeground)
      return;

    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (showNow)
      flags |= SWP_SHOWWINDOW;
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, flags);
    needsTopmost = false;

    if (fgRoot && fgRoot != window && fgRoot != unpassableForeground &&
        isWindowAbove(fgRoot, window)) {
      const UINT reorderFlags =
          SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
      SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, reorderFlags);
      SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, reorderFlags);
      if (isWindowAbove(fgRoot, window))
        unpassableForeground = fgRoot;
    }
  }

  void startAnimTimer() {
    if (window && !timerActive)
      timerActive = SetTimer(window, kAnimTimerId, kAnimIntervalMs, nullptr) != 0;
  }

  void stopAnimTimer() {
    if (window && timerActive) {
      KillTimer(window, kAnimTimerId);
      timerActive = false;
    }
  }

  static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *self = reinterpret_cast<VoiceOverlayWindow *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = reinterpret_cast<VoiceOverlayWindow *>(
          reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
      SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
      return DefWindowProcW(w, msg, wp, lp);
    if (msg == WM_NCDESTROY) {
      self->window = nullptr;
      self->timerActive = false;
      self->needsTopmost = false;
      self->unpassableForeground = nullptr;
      return 0;
    }
    if (msg == WM_MOUSEACTIVATE)
      return MA_NOACTIVATE;
    if (msg == WM_SETTINGCHANGE && self->darkMode == 2) {
      self->systemDarkLoaded = false;
      if (self->renderState != VoiceOverlayState::Hidden && !self->rendering)
        self->renderFrame();
      return 0;
    }
    if (msg == WM_DPICHANGED) {
      self->cachedDpi = 0;
      if (self->renderState != VoiceOverlayState::Hidden) {
        if (self->rendering)
          self->dpiChangedDuringRender = true;
        else
          self->renderFrame();
      }
      return 0;
    }
    if (msg == WM_TIMER) {
      if (wp == kAutoHideTimerId) {
        KillTimer(w, kAutoHideTimerId);
        self->hide();
        return 0;
      }
      if (wp == kAnimTimerId) {
        self->renderFrame();
        return 0;
      }
    }
    return DefWindowProcW(w, msg, wp, lp);
  }

  void activeMonitorWorkArea(RECT &work, UINT &dpi) const {
    HWND fg = GetForegroundWindow();
    HMONITOR monitor = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST)
                          : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (monitor && GetMonitorInfoW(monitor, &mi)) {
      work = mi.rcWork;
    } else {
      SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    dpi = dpiForMonitorOrWindow(monitor, window ? window : fg);
  }

  std::wstring statusLabel(VoiceOverlayState s) const {
    switch (s) {
    case VoiceOverlayState::Loading:
      return japaneseUi ? L"準備中…" : L"准备中…";
    case VoiceOverlayState::Transcribing:
      return japaneseUi ? L"認識中…" : L"正在识别…";
    case VoiceOverlayState::RecordingHold:
    case VoiceOverlayState::RecordingToggle:
    case VoiceOverlayState::Preview:
    case VoiceOverlayState::Notice:
      return messageText;
    default:
      return {};
    }
  }

  float measureBadgeWidth(const std::wstring &badge, float scale) const {
    if (!writing || !badgeFormat || badge.empty())
      return 48.f * scale;
    Ptr<IDWriteTextLayout> layout;
    if (FAILED(writing->CreateTextLayout(badge.data(), static_cast<UINT32>(badge.size()),
                                         badgeFormat, 400.f, 40.f, layout.out())))
      return 48.f * scale;
    DWRITE_TEXT_METRICS m{};
    if (FAILED(layout->GetMetrics(&m)))
      return 48.f * scale;
    return std::max(34.f * scale, m.widthIncludingTrailingWhitespace + 16.f * scale);
  }

  float measureMessageWidth(const std::wstring &msg, float scale) const {
    if (!writing || !textFormat || msg.empty())
      return 120.f * scale;
    Ptr<IDWriteTextLayout> layout;
    if (FAILED(writing->CreateTextLayout(msg.data(), static_cast<UINT32>(msg.size()),
                                         textFormat, 800.f, 40.f, layout.out())))
      return 160.f * scale;
    DWRITE_TEXT_METRICS m{};
    if (FAILED(layout->GetMetrics(&m)))
      return 160.f * scale;
    return m.widthIncludingTrailingWhitespace;
  }

public:
  VoiceOverlayWindow() = default;
  VoiceOverlayWindow(const VoiceOverlayWindow &) = delete;
  VoiceOverlayWindow &operator=(const VoiceOverlayWindow &) = delete;
  ~VoiceOverlayWindow() { destroy(); }

  void setThemePack(const std::shared_ptr<const finputTheme::ThemePack> &pack) {
    if (pack && pack->valid) {
      if (!themeRuntime.isLoaded() || themeRuntime.stamp() != pack->stamp)
        themeRuntime.loadPack(*pack);
    } else if (themeRuntime.isLoaded()) {
      themeRuntime.reset();
    }
  }

  void applyAppearance(const Appearance &ui) {
    darkMode = ui.darkMode;
    systemDarkLoaded = false;
    fontName = ui.font.empty() ? defaultCandidateFont : ui.font;
    cachedDpi = 0; // Rebuild text formats on next frame if font changed.
    lightColors = readCandidatePalette(ui, false);
    darkColors = readCandidatePalette(ui, true);
    lightAccentColor = ui.lightAccent.empty()
                           ? lightColors.mark
                           : parseColor(ui.lightAccent.c_str(), lightColors.mark);
    darkAccentColor = ui.darkAccent.empty()
                          ? darkColors.mark
                          : parseColor(ui.darkAccent.c_str(), darkColors.mark);
    themeRuntime.syncWithAppearance(ui);
    hasSurface = themeRuntime.hasActiveSurfaceShader();
    lightWaves = hasSurface ? parseGradientStops(ui.lightBackgroundWaves) : std::vector<COLORREF>();
    darkWaves = hasSurface ? parseGradientStops(ui.darkBackgroundWaves) : std::vector<COLORREF>();
    position = ui.voice.position == L"top" ? L"top" : L"bottom";
    japaneseUi = ui.japaneseUI == 1 ||
                 (ui.japaneseUI == 2 && (GetUserDefaultUILanguage() & 0x3ff) == 0x11);
    if (ui.voice.language == L"zh")
      languageBadge = L"中";
    else if (ui.voice.language == L"ja")
      languageBadge = L"日";
    else if (ui.voice.language == L"en")
      languageBadge = L"EN";
    else if (ui.voice.language == L"follow")
      languageBadge = japaneseUi ? L"連動" : L"联动";
    else
      languageBadge = japaneseUi ? L"自動" : L"自动";
    if (renderState != VoiceOverlayState::Hidden)
      renderFrame();
  }

  void setState(VoiceOverlayState next, const std::wstring &text = L"") {
    if (next == VoiceOverlayState::Hidden) {
      hide();
      return;
    }
    if (!ensureWindow())
      return;
    KillTimer(window, kAutoHideTimerId);
    const ULONGLONG now = GetTickCount64();
    if (renderState == VoiceOverlayState::Hidden || fadingOut) {
      stateStartTick = now;
      displayLevels.fill(0.f);
      displayRms = 0.f;
    }
    if ((next == VoiceOverlayState::RecordingHold || next == VoiceOverlayState::RecordingToggle) &&
        state != VoiceOverlayState::RecordingHold && state != VoiceOverlayState::RecordingToggle) {
      recordStartTick = now;
      readyBurstTick = now;
    }
    state = next;
    renderState = next;
    messageText = text;
    fadingOut = false;
    needsTopmost = true;
    unpassableForeground = nullptr;
    startAnimTimer();
    renderFrame();
  }

  void showPreview(const std::wstring &text,
                   UINT durationMs = static_cast<UINT>(Spec::kDefaultPreviewMs)) {
    setState(VoiceOverlayState::Preview, text);
    if (window)
      SetTimer(window, kAutoHideTimerId, durationMs, nullptr);
  }

  void showNotice(const std::wstring &text,
                  UINT durationMs = static_cast<UINT>(Spec::kDefaultNoticeMs)) {
    setState(VoiceOverlayState::Notice, text);
    if (window)
      SetTimer(window, kAutoHideTimerId, durationMs, nullptr);
  }

  void setLevels(const std::array<float, kSpectrumBands> &levels, float rms) {
    targetLevels = levels;
    targetRms = std::clamp(rms, 0.f, 1.f);
  }

  void hide() {
    if (renderState == VoiceOverlayState::Hidden)
      return;
    if (!window) {
      state = VoiceOverlayState::Hidden;
      renderState = VoiceOverlayState::Hidden;
      return;
    }
    KillTimer(window, kAutoHideTimerId);
    if (!fadingOut) {
      fadingOut = true;
      fadeStartTick = GetTickCount64();
      state = VoiceOverlayState::Hidden;
      startAnimTimer();
    }
  }

  void hideImmediate() {
    fadingOut = false;
    needsTopmost = false;
    unpassableForeground = nullptr;
    state = VoiceOverlayState::Hidden;
    renderState = VoiceOverlayState::Hidden;
    stopAnimTimer();
    if (window) {
      KillTimer(window, kAutoHideTimerId);
      ShowWindow(window, SW_HIDE);
    }
  }

  void destroy() {
    hideImmediate();
    surfaceBitmap.reset();
    pillLayer.reset();
    pillClip.reset();
    brush.reset();
    target.reset();
    releaseDib();
    textFormat.reset();
    badgeFormat.reset();
    if (window) {
      DestroyWindow(window);
      window = nullptr;
    }
  }

  bool isVisible() const { return renderState != VoiceOverlayState::Hidden; }
  HWND handle() const { return window; }

  bool renderFrame() {
    if (renderState == VoiceOverlayState::Hidden || rendering)
      return false;
    if (!ensureWindow() || !ensureTarget())
      return false;

    rendering = true;
    dpiChangedDuringRender = false;
    struct RenderGuard {
      bool &flag;
      ~RenderGuard() { flag = false; }
    } renderGuard{rendering};

    const ULONGLONG now = GetTickCount64();
    float alpha = 1.f;
    float slideOffsetDip = 0.f;
    if (fadingOut) {
      const float t = static_cast<float>(now - fadeStartTick) / Spec::kFadeOutMs;
      if (t >= 1.f) {
        hideImmediate();
        return true;
      }
      alpha = 1.f - easeOutCubic(t);
      slideOffsetDip = (position == L"top" ? -6.f : 6.f) * t;
    } else {
      const float t = static_cast<float>(now - stateStartTick) / Spec::kFadeInMs;
      const float eased = easeOutCubic(t);
      alpha = eased;
      slideOffsetDip = (position == L"top" ? -8.f : 8.f) * (1.f - eased);
    }

    // Smoothly interpolate spectrum levels at 60fps.
    for (size_t i = 0; i < kSpectrumBands; ++i) {
      const float diff = targetLevels[i] - displayLevels[i];
      displayLevels[i] += diff * (diff > 0.f ? 0.60f : 0.26f);
    }
    displayRms += (targetRms - displayRms) * (targetRms > displayRms ? 0.55f : 0.28f);

    RECT work{};
    UINT dpi = 96;
    activeMonitorWorkArea(work, dpi);
    if (!ensureFormats(dpi))
      return false;

    const float scale = static_cast<float>(dpi) / 96.f;
    const float margin = std::round(Spec::kMarginDip * scale);
    const float pillHeight = std::round(Spec::kPillHeightDip * scale);

    const bool isRec = renderState == VoiceOverlayState::RecordingHold ||
                       renderState == VoiceOverlayState::RecordingToggle;
    std::wstring rightText = languageBadge;
    if (isRec) {
      const unsigned secs = static_cast<unsigned>((now - recordStartTick) / 1000ULL);
      wchar_t buf[32]{};
      swprintf_s(buf, L"%s · %u:%02u", languageBadge.c_str(), secs / 60U, secs % 60U);
      rightText = buf;
    }
    const float badgeW = measureBadgeWidth(rightText, scale);

    float pillWidth = 264.f * scale;
    std::wstring label = statusLabel(renderState);
    if (renderState == VoiceOverlayState::Preview || renderState == VoiceOverlayState::Notice) {
      const float msgW = measureMessageWidth(label, scale);
      pillWidth = std::clamp(msgW + 84.f * scale, 220.f * scale, 420.f * scale);
    } else if (isRec && !label.empty()) {
      pillWidth = std::clamp(measureMessageWidth(label, scale) + badgeW + 86.f * scale,
                             264.f * scale, 520.f * scale);
    } else if (renderState == VoiceOverlayState::Loading ||
               renderState == VoiceOverlayState::Transcribing) {
      const float msgW = measureMessageWidth(label, scale);
      pillWidth = std::clamp(msgW + badgeW + 86.f * scale, 232.f * scale, 340.f * scale);
    } else if (isRec) {
      // Quantize width to 16 px steps so ticking timer digits do not trigger
      // per-second GDI DIB reallocation or horizontal capsule jitter.
      const float rawW = std::max(264.f * scale, badgeW + 206.f * scale);
      pillWidth = std::ceil(rawW / 16.f) * 16.f;
    }

    const int totalW = static_cast<int>(std::round(pillWidth)) + static_cast<int>(margin) * 2;
    const int totalH = static_cast<int>(pillHeight) + static_cast<int>(margin) * 2;
    pillWidth = static_cast<float>(totalW - static_cast<int>(margin) * 2);
    if (!ensureDib(totalW, totalH))
      return false;

    RECT bindRect{0, 0, totalW, totalH};
    if (FAILED(target->BindDC(memDc, &bindRect))) {
      resetRenderResources();
      return false;
    }

    target->SetDpi(96.f, 96.f);
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (textParams)
      target->SetTextRenderingParams(textParams);

    const bool dark = isDarkTheme();
    const CandidatePalette &colors = dark ? darkColors : lightColors;
    const D2D1_COLOR_F themeMark = colorWithAlpha(colors.mark, 1.f);
    const D2D1_COLOR_F themeAccent = colorWithAlpha(dark ? darkAccentColor : lightAccentColor, 1.f);
    const D2D1_COLOR_F readyGreen =
        dark ? D2D1::ColorF(0.133f, 0.773f, 0.369f, 1.f)
             : D2D1::ColorF(0.086f, 0.639f, 0.290f, 1.f);
    const D2D1_COLOR_F warmNotice =
        dark ? D2D1::ColorF(0.961f, 0.620f, 0.043f, 1.f)
             : D2D1::ColorF(0.851f, 0.467f, 0.024f, 1.f);

    const bool inReadyBurst = isRec && readyBurstTick > 0 && now >= readyBurstTick &&
                              (now - readyBurstTick) < static_cast<ULONGLONG>(Spec::kReadyBurstMs);
    const float readyBurstT =
        inReadyBurst ? static_cast<float>(now - readyBurstTick) / static_cast<float>(Spec::kReadyBurstMs)
                     : 1.f;

    const float timeSec = static_cast<float>(now % 600000ULL) * 0.001f;
    const float pillRadius = pillHeight * 0.5f;
    const D2D1_ROUNDED_RECT pillRect = D2D1::RoundedRect(
        D2D1::RectF(margin, margin, margin + pillWidth, margin + pillHeight), pillRadius,
        pillRadius);

    target->BeginDraw();
    target->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

    // Ambient outer glow rings strictly following Finput's active color theme
    {
      const float glowBoost = isRec ? (0.42f + 0.50f * displayRms + (inReadyBurst ? 0.25f * (1.f - readyBurstT) : 0.f)) : 0.32f;
      D2D1_COLOR_F glowTint =
          renderState == VoiceOverlayState::Notice || renderState == VoiceOverlayState::Loading
              ? warmNotice
              : (inReadyBurst ? lerpColor(themeAccent, readyGreen, 1.f - readyBurstT) : themeAccent);
      for (int ring = 3; ring >= 1; --ring) {
        const float expand = static_cast<float>(ring) * 3.2f * scale;
        const float r = pillRadius + expand;
        const float ringAlpha = alpha * glowBoost * (0.14f / static_cast<float>(ring));
        brush->SetColor(D2D1::ColorF(glowTint.r, glowTint.g, glowTint.b, ringAlpha));
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(margin - expand, margin - expand,
                                          margin + pillWidth + expand, margin + pillHeight + expand),
                              r, r),
            brush);
      }
    }

    const int winX = work.left + (work.right - work.left - totalW) / 2;
    const int baseY =
        position == L"top"
            ? work.top + static_cast<int>(std::lround(Spec::kTopEdgeOffsetDip * scale - margin))
            : work.bottom - totalH -
                  static_cast<int>(std::lround(Spec::kBottomEdgeOffsetDip * scale - margin));
    const int winY = baseY + static_cast<int>(std::lround(slideOffsetDip * scale));

    if (!hasSurface || !drawSurfaceBackground(pillRect, dark, alpha, now)) {
      D2D1_COLOR_F bg = colorWithAlpha(colors.background, dark ? 0.94f : 0.96f);
      bg.a *= alpha;
      brush->SetColor(bg);
      target->FillRoundedRectangle(pillRect, brush);
    }

    const float pillWDip = pillWidth / scale;
    const float pillHDip = pillHeight / scale;
    const float pillRadiusDip = pillRadius / scale;
    auto runVoiceLuaLayer = [&](const char *layerName, float ox, float oy, float wDip, float hDip,
                                float cxDip, float cyDip, float cwDip, float chDip) {
      finputTheme::OverlayDrawContext octx;
      octx.width = wDip;
      octx.height = hDip;
      octx.scale = scale;
      octx.time = timeSec;
      octx.alpha = alpha;
      octx.dark = dark;
      octx.layer = layerName;
      octx.lang = japaneseUi ? "ja" : "zh";
      octx.voiceRms = displayRms;
      octx.originX = ox;
      octx.originY = oy;
      octx.cardX = cxDip;
      octx.cardY = cyDip;
      octx.cardWidth = cwDip;
      octx.cardHeight = chDip;
      octx.cornerRadius = pillRadiusDip;
      themeRuntime.renderOverlay(drawing, target, writing, brush, octx);
    };

    if (themeRuntime.hasActiveOverlay("foreground")) {
      if (pillClip) {
        D2D1_ROUNDED_RECT old{};
        pillClip->GetRoundedRect(&old);
        if (old.rect.left != pillRect.rect.left || old.rect.top != pillRect.rect.top ||
            old.rect.right != pillRect.rect.right || old.rect.bottom != pillRect.rect.bottom ||
            old.radiusX != pillRect.radiusX)
          pillClip.reset();
      }
      if ((pillLayer || SUCCEEDED(target->CreateLayer(nullptr, pillLayer.out()))) &&
          (pillClip || SUCCEEDED(drawing->CreateRoundedRectangleGeometry(pillRect, pillClip.out())))) {
        target->PushLayer(D2D1::LayerParameters(pillRect.rect, pillClip), pillLayer);
        runVoiceLuaLayer("foreground", margin, margin, pillWDip, pillHDip, 0.f, 0.f, pillWDip, pillHDip);
        target->PopLayer();
      }
    }

    // Animated flowing gradient border around the capsule using Finput's theme colors.
    const float orbit = timeSec * (isRec ? 2.2f : 1.4f);
    const float cx = margin + pillWidth * 0.5f;
    const float cy = margin + pillHeight * 0.5f;
    const float dx = std::cos(orbit) * (pillWidth * 0.5f);
    const float dy = std::sin(orbit) * (pillHeight * 0.5f);

    const auto &activeWaves = dark ? darkWaves : lightWaves;
    D2D1_COLOR_F edgeA =
        renderState == VoiceOverlayState::Notice
            ? warmNotice
            : (hasSurface && activeWaves.size() >= 3
                   ? colorWithAlpha(activeWaves[0], 1.f)
                   : lerpColor(colorWithAlpha(colors.line, 1.f), themeMark, isRec ? 0.75f : 0.45f));
    D2D1_COLOR_F edgeB =
        renderState == VoiceOverlayState::Notice
            ? colorWithAlpha(colors.line, 1.f)
            : (hasSurface && activeWaves.size() >= 3
                   ? colorWithAlpha(activeWaves[2], 1.f)
                   : lerpColor(themeAccent, D2D1::ColorF(1.f, 1.f, 1.f, 1.f), dark ? 0.25f : 0.08f));
    edgeA.a = alpha * (hasSurface ? (dark ? 0.55f : 0.48f) : (isRec ? (0.65f + 0.35f * displayRms) : 0.65f));
    edgeB.a = alpha * (hasSurface ? (dark ? 0.72f : 0.62f) : 0.92f);

    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, edgeA},
        {0.5f, edgeB},
        {1.0f, edgeA},
    };
    Ptr<ID2D1GradientStopCollection> stopColl;
    Ptr<ID2D1LinearGradientBrush> borderBrush;
    {
      if (SUCCEEDED(target->CreateGradientStopCollection(stops, 3, stopColl.out())) &&
          SUCCEEDED(target->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - dx, cy - dy),
                                                  D2D1::Point2F(cx + dx, cy + dy)),
              stopColl, borderBrush.out()))) {
        target->DrawRoundedRectangle(pillRect, borderBrush, 1.65f * scale);
      } else {
        brush->SetColor(edgeB);
        target->DrawRoundedRectangle(pillRect, brush, 1.5f * scale);
      }
    }

    if (themeRuntime.hasActiveOverlay("overhang") && themeRuntime.overhangHeight() > 0.f) {
      const float ohDip = themeRuntime.overhangHeight();
      runVoiceLuaLayer("overhang", margin, margin - ohDip * scale, pillWDip, ohDip, 0.f, 0.f, pillWDip, ohDip);
    }
    if (themeRuntime.hasActiveOverlay("ambient")) {
      runVoiceLuaLayer("ambient", 0.f, 0.f, static_cast<float>(totalW) / scale,
                       static_cast<float>(totalH) / scale, margin / scale, margin / scale,
                       pillWDip, pillHDip);
    }

    // Left status cue:
    // - Loading: amber dot + rotating theme-accent arc
    // - Recording (ready): vibrant green dot + pulsing green halo + 380ms burst ring
    // - Transcribing: rotating theme-accent arc
    const float iconCx = margin + 23.f * scale;
    const float iconCy = cy;
    if (isRec) {
      if (inReadyBurst) {
        const float burstR = (5.f + 13.f * easeOutCubic(readyBurstT)) * scale;
        D2D1_COLOR_F ringColor = readyGreen;
        ringColor.a = alpha * (1.f - readyBurstT) * 0.85f;
        brush->SetColor(ringColor);
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), burstR, burstR),
                            brush, 1.8f * scale);
      }
      const float pulse = 0.5f + 0.5f * std::sin(timeSec * 5.2f);
      const float outerR = (7.2f + 2.8f * pulse + 3.5f * displayRms) * scale;
      D2D1_COLOR_F pulseColor = readyGreen;
      pulseColor.a = alpha * (0.28f + 0.25f * displayRms);
      brush->SetColor(pulseColor);
      target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), outerR, outerR), brush);

      D2D1_COLOR_F coreColor = readyGreen;
      coreColor.a = alpha;
      brush->SetColor(coreColor);
      target->FillEllipse(
          D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), 4.8f * scale, 4.8f * scale), brush);
      if (renderState == VoiceOverlayState::RecordingToggle) {
        // Subtle inner white dot indicates hands-free locked toggle mode.
        brush->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, alpha * 0.92f));
        target->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), 1.8f * scale, 1.8f * scale), brush);
      }
    } else if (renderState == VoiceOverlayState::Loading ||
               renderState == VoiceOverlayState::Transcribing) {
      const float r = renderState == VoiceOverlayState::Loading ? 7.2f * scale : 6.2f * scale;
      const float startAngle = timeSec * 5.5f;
      D2D1_COLOR_F arcColor = themeAccent;
      for (int s = 0; s < 10; ++s) {
        const float a0 = startAngle + static_cast<float>(s) * 0.35f;
        const float a1 = a0 + 0.35f;
        arcColor.a = alpha * (0.2f + 0.8f * (static_cast<float>(s) / 9.f));
        brush->SetColor(arcColor);
        target->DrawLine(D2D1::Point2F(iconCx + std::cos(a0) * r, iconCy + std::sin(a0) * r),
                         D2D1::Point2F(iconCx + std::cos(a1) * r, iconCy + std::sin(a1) * r),
                         brush, 1.9f * scale);
      }
      if (renderState == VoiceOverlayState::Loading) {
        D2D1_COLOR_F amberDot = warmNotice;
        amberDot.a = alpha;
        brush->SetColor(amberDot);
        target->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), 3.4f * scale, 3.4f * scale), brush);
      }
    } else if (renderState == VoiceOverlayState::Preview) {
      D2D1_COLOR_F okColor = readyGreen;
      okColor.a = alpha;
      brush->SetColor(okColor);
      target->DrawLine(D2D1::Point2F(iconCx - 4.5f * scale, iconCy + 0.5f * scale),
                       D2D1::Point2F(iconCx - 1.2f * scale, iconCy + 4.0f * scale), brush,
                       2.0f * scale);
      target->DrawLine(D2D1::Point2F(iconCx - 1.2f * scale, iconCy + 4.0f * scale),
                       D2D1::Point2F(iconCx + 5.0f * scale, iconCy - 3.5f * scale), brush,
                       2.0f * scale);
    } else {
      D2D1_COLOR_F warn = warmNotice;
      warn.a = alpha;
      brush->SetColor(warn);
      target->FillEllipse(
          D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), 4.5f * scale, 4.5f * scale), brush);
    }

    // Right language/timer chip (hidden in Preview/Notice to maximize text space).
    float contentRight = margin + pillWidth - 16.f * scale;
    if (isRec || renderState == VoiceOverlayState::Loading ||
        renderState == VoiceOverlayState::Transcribing) {
      const float chipH = 22.f * scale;
      const float chipX = margin + pillWidth - 12.f * scale - badgeW;
      const float chipY = cy - chipH * 0.5f;
      D2D1_COLOR_F chipBg = colorWithAlpha(colors.tint, hasSurface ? 0.72f : (dark ? 0.85f : 0.95f));
      chipBg.a *= alpha;
      brush->SetColor(chipBg);
      target->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(chipX, chipY, chipX + badgeW, chipY + chipH),
                            chipH * 0.5f, chipH * 0.5f),
          brush);

      D2D1_COLOR_F chipText = colorWithAlpha(colors.soft, 1.f);
      chipText.a *= alpha;
      brush->SetColor(chipText);
      target->DrawTextW(rightText.data(), static_cast<UINT32>(rightText.size()), badgeFormat,
                        D2D1::RectF(chipX, chipY, chipX + badgeW, chipY + chipH), brush);
      contentRight = chipX - 10.f * scale;
    }

    // Center content: 16-bar live spectrum (pure theme gradient) or status/preview text.
    const float contentLeft = margin + 40.f * scale;
    if (isRec && label.empty()) {
      const float availW = std::max(60.f * scale, contentRight - contentLeft);
      const float barPitch = availW / static_cast<float>(kSpectrumBands);
      const float barW = std::clamp(barPitch * 0.52f, 2.2f * scale, 4.2f * scale);
      const float maxBarH = Spec::kMaxBarHDip * scale;
      const float minBarH = Spec::kMinBarHDip * scale;
      for (size_t i = 0; i < kSpectrumBands; ++i) {
        const float wave = 0.03f + 0.025f * std::sin(timeSec * 4.5f + static_cast<float>(i) * 0.55f);
        const float energy = std::clamp(std::max(wave, displayLevels[i]), 0.f, 1.f);
        const float barH = minBarH + (maxBarH - minBarH) * energy;
        const float bx = contentLeft + (static_cast<float>(i) + 0.5f) * barPitch - barW * 0.5f;
        const float by = cy - barH * 0.5f;
        D2D1_COLOR_F barColor = lerpColor(themeMark, themeAccent, 0.25f + 0.75f * energy);
        barColor.a = alpha * (0.68f + 0.32f * energy);
        brush->SetColor(barColor);
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(bx, by, bx + barW, by + barH), barW * 0.5f, barW * 0.5f),
            brush);
      }
    } else if (!label.empty()) {
      D2D1_COLOR_F ink = colorWithAlpha(colors.ink, 1.f);
      ink.a *= alpha;
      brush->SetColor(ink);
      target->DrawTextW(label.data(), static_cast<UINT32>(label.size()), textFormat,
                        D2D1::RectF(contentLeft, margin, contentRight, margin + pillHeight), brush,
                        D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    if (FAILED(target->EndDraw())) {
      resetRenderResources();
      return false;
    }

    POINT dstPt{winX, winY};
    SIZE dstSize{totalW, totalH};
    POINT srcPt{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(window, screen, &dstPt, &dstSize, memDc, &srcPt, 0, &blend, ULW_ALPHA);
    if (screen)
      ReleaseDC(nullptr, screen);
    const bool wasVisible = IsWindowVisible(window) != FALSE;
    if (!fadingOut) {
      const bool lostTopmost = (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;
      if (!wasVisible || lostTopmost || needsTopmost || now - lastTopmostTick >= 500ULL) {
        lastTopmostTick = now;
        ensureTopmost(!wasVisible);
      }
    } else if (!wasVisible) {
      ShowWindow(window, SW_SHOWNOACTIVATE);
    }
    if (dpiChangedDuringRender && renderState != VoiceOverlayState::Hidden) {
      dpiChangedDuringRender = false;
      rendering = false;
      return renderFrame();
    }
    return true;
  }
};

} // namespace voice
