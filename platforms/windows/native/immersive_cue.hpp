#pragma once
#include "popup.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

// Lightweight layered Direct2D transition cue shown near the caret once a Caps
// Lock hold passes the single-tap threshold, bridging the 1-second hold and the
// brief process startup gap before the full-screen immersive editor appears.
class ImmersiveCue {
  static constexpr UINT_PTR animTimer = 1;
  static constexpr UINT animIntervalMs = 16;

public:
  static constexpr ULONGLONG showDelayMs = 200;
  static constexpr ULONGLONG holdDurationMs = 1000;
  static constexpr ULONGLONG enterFadeMs = 120;
  static constexpr ULONGLONG launchMaxMs = 1500;
  static constexpr ULONGLONG exitFadeMs = 110;

  enum class Phase { Hidden, Holding, Launching, FadingOut };

  static float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
  }

  static float computeHoldProgress(ULONGLONG holdStartMs, ULONGLONG nowMs) {
    if (nowMs <= holdStartMs + showDelayMs)
      return 0.f;
    const ULONGLONG span = holdDurationMs > showDelayMs ? holdDurationMs - showDelayMs : 1;
    const ULONGLONG elapsed = nowMs - (holdStartMs + showDelayMs);
    return std::clamp(static_cast<float>(elapsed) / static_cast<float>(span), 0.f, 1.f);
  }

  static POINT computePillPosition(const RECT &anchor, const RECT &work, SIZE size, int gap) {
    LONG x = anchor.right + gap;
    LONG y = anchor.bottom + gap;
    if (x + size.cx > work.right)
      x = anchor.left - gap - size.cx;
    if (y + size.cy > work.bottom)
      y = anchor.top - gap - size.cy;
    return POINT{
        std::clamp(x, work.left, std::max(work.left, work.right - size.cx)),
        std::clamp(y, work.top, std::max(work.top, work.bottom - size.cy))};
  }

private:
  Ptr<ID2D1Factory> drawing;
  Ptr<IDWriteFactory> writing;
  Ptr<ID2D1DCRenderTarget> target;
  Ptr<ID2D1SolidColorBrush> brush;
  Ptr<IDWriteTextFormat> textFormat;
  Ptr<IDWriteRenderingParams> textParams;
  Ptr<ID2D1StrokeStyle> roundStroke;

  HWND window = nullptr;
  HDC memDc = nullptr;
  HBITMAP dib = nullptr;
  HGDIOBJ oldBitmap = nullptr;
  void *dibBits = nullptr;
  int dibWidth = 0, dibHeight = 0;

  UINT cachedDpi = 0;
  bool japaneseUi = false;
  bool animateMotion = true;
  Phase phase = Phase::Hidden;
  ULONGLONG holdStartTick = 0;
  ULONGLONG shownTick = 0;
  ULONGLONG launchTick = 0;
  ULONGLONG fadeOutTick = 0;
  float fadeStartAlpha = 1.f;
  POINT basePosition{};
  SIZE pillSize{};

  static bool clientAreaAnimationsEnabled() {
    BOOL enabled = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) ? (enabled != FALSE)
                                                                              : true;
  }

  static bool isImmersiveEditorForeground() {
    HWND fg = GetForegroundWindow();
    return fg && GetPropW(fg, L"Finput.ImmersiveEditor") != nullptr;
  }

  bool ensureFactories() {
    if (!drawing && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, drawing.out())))
      return false;
    if (!writing && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                               reinterpret_cast<IUnknown **>(writing.out()))))
      return false;
    if (!textParams) {
      writing->CreateCustomRenderingParams(
          1.6f, 0.0f, 0.0f, DWRITE_PIXEL_GEOMETRY_FLAT,
          DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, textParams.out());
    }
    return true;
  }

  bool ensureFormat(UINT dpi) {
    if (!ensureFactories())
      return false;
    if (!dpi)
      dpi = 96;
    if (cachedDpi == dpi && textFormat)
      return true;
    cachedDpi = dpi;
    const float scale = static_cast<float>(dpi) / 96.f;
    const wchar_t *primary = japaneseUi ? L"Yu Gothic UI" : L"Microsoft YaHei UI";
    Ptr<IDWriteTextFormat> fmt;
    if (FAILED(writing->CreateTextFormat(primary, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         12.5f * scale, L"", fmt.out()))) {
      if (FAILED(writing->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                           12.5f * scale, L"", fmt.out())))
        return false;
    }
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    textFormat.keep(fmt);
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
    }
    if (!brush && FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0u), brush.out()))) {
      target.reset();
      return false;
    }
    return true;
  }

  bool ensureSurface(int width, int height) {
    if (memDc && dib && dibWidth == width && dibHeight == height)
      return true;
    releaseSurface();
    memDc = CreateCompatibleDC(nullptr);
    if (!memDc)
      return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    dib = CreateDIBSection(memDc, &info, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    if (!dib || !dibBits) {
      releaseSurface();
      return false;
    }
    oldBitmap = SelectObject(memDc, dib);
    dibWidth = width;
    dibHeight = height;
    return true;
  }

  void releaseSurface() {
    if (memDc && oldBitmap) {
      SelectObject(memDc, oldBitmap);
      oldBitmap = nullptr;
    }
    if (dib) {
      DeleteObject(dib);
      dib = nullptr;
    }
    if (memDc) {
      DeleteDC(memDc);
      memDc = nullptr;
    }
    dibBits = nullptr;
    dibWidth = 0;
    dibHeight = 0;
  }

  void drawArc(float cx, float cy, float radius, float startDeg, float sweepDeg, float strokeWidth,
               const D2D1_COLOR_F &color) {
    if (sweepDeg <= 0.5f)
      return;
    brush->SetColor(color);
    if (sweepDeg >= 359.5f) {
      target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush, strokeWidth);
      return;
    }
    constexpr float kDegToRad = 3.14159265358979323846f / 180.f;
    const float a0 = startDeg * kDegToRad;
    const float a1 = (startDeg + sweepDeg) * kDegToRad;
    const D2D1_POINT_2F p0 = D2D1::Point2F(cx + radius * std::cos(a0), cy + radius * std::sin(a0));
    const D2D1_POINT_2F p1 = D2D1::Point2F(cx + radius * std::cos(a1), cy + radius * std::sin(a1));

    Ptr<ID2D1PathGeometry> geo;
    if (FAILED(drawing->CreatePathGeometry(geo.out())))
      return;
    Ptr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.out())))
      return;
    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(
        p1, D2D1::SizeF(radius, radius), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
        sweepDeg > 180.f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
      return;

    if (!roundStroke) {
      const D2D1_STROKE_STYLE_PROPERTIES props =
          D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
      drawing->CreateStrokeStyle(&props, nullptr, 0, roundStroke.out());
    }
    target->DrawGeometry(geo, brush, strokeWidth, roundStroke);
  }

  bool renderFrame(ULONGLONG now) {
    if (!window || phase == Phase::Hidden)
      return false;
    if (!ensureTarget() || !ensureFormat(cachedDpi) || !ensureSurface(pillSize.cx, pillSize.cy))
      return false;

    const float scale = static_cast<float>(cachedDpi ? cachedDpi : 96) / 96.f;
    float alpha = 1.f;
    float yShift = 0.f;
    float progress = 1.f;
    float pulse = 0.f;

    if (phase == Phase::Holding) {
      progress = computeHoldProgress(holdStartTick, now);
      if (animateMotion) {
        const float enterT =
            std::clamp(static_cast<float>(now >= shownTick ? now - shownTick : 0) /
                           static_cast<float>(enterFadeMs),
                       0.f, 1.f);
        const float eased = easeOutCubic(enterT);
        alpha = eased;
        yShift = (1.f - eased) * 5.f * scale;
      }
    } else if (phase == Phase::Launching) {
      progress = 1.f;
      if (animateMotion) {
        const float enterT =
            std::clamp(static_cast<float>(now >= shownTick ? now - shownTick : 0) /
                           static_cast<float>(enterFadeMs),
                       0.f, 1.f);
        alpha = easeOutCubic(enterT);
        const float launchElapsed = static_cast<float>(now >= launchTick ? now - launchTick : 0);
        pulse = 0.5f - 0.5f * std::cos(launchElapsed * 0.0085f);
      }
    } else if (phase == Phase::FadingOut) {
      progress = 1.f;
      const float fadeT =
          std::clamp(static_cast<float>(now >= fadeOutTick ? now - fadeOutTick : 0) /
                         static_cast<float>(exitFadeMs),
                     0.f, 1.f);
      if (fadeT >= 1.f)
        return false;
      alpha = fadeStartAlpha * (1.f - easeOutCubic(fadeT));
      yShift = animateMotion ? -easeOutCubic(fadeT) * 3.f * scale : 0.f;
    }

    RECT bounds{0, 0, dibWidth, dibHeight};
    if (FAILED(target->BindDC(memDc, &bounds)))
      return false;

    target->SetDpi(96.f, 96.f);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (textParams)
      target->SetTextRenderingParams(textParams);

    target->BeginDraw();
    target->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

    const float pad = 4.f * scale;
    const float pillW = static_cast<float>(dibWidth) - pad * 2.f;
    const float pillH = static_cast<float>(dibHeight) - pad * 2.f;
    const float radius = pillH * 0.5f;

    // Subtle soft dark shadow halo around the stationery pill.
    for (int i = 2; i >= 1; --i) {
      const float spread = static_cast<float>(i) * 1.5f * scale;
      brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, (i == 2 ? 0.14f : 0.24f) * alpha));
      target->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(pad - spread * 0.5f, pad + spread * 0.5f,
                                        pad + pillW + spread * 0.5f, pad + pillH + spread),
                            radius + spread * 0.4f, radius + spread * 0.4f),
          brush);
    }

    // Warm dark cotton-paper body (#1C1B18) with subtle 1px border (#433C31).
    const D2D1_ROUNDED_RECT pillRect =
        D2D1::RoundedRect(D2D1::RectF(pad, pad, pad + pillW, pad + pillH), radius, radius);
    brush->SetColor(D2D1::ColorF(0x1C / 255.f, 0x1B / 255.f, 0x18 / 255.f, 0.96f * alpha));
    target->FillRoundedRectangle(pillRect, brush);

    const float rimBoost = phase == Phase::Launching ? (0.18f + 0.18f * pulse) : 0.f;
    brush->SetColor(D2D1::ColorF(
        std::min(1.f, (0x43 / 255.f) + rimBoost * 0.65f),
        std::min(1.f, (0x3C / 255.f) + rimBoost * 0.50f),
        std::min(1.f, (0x31 / 255.f) + rimBoost * 0.25f),
        0.95f * alpha));
    target->DrawRoundedRectangle(pillRect, brush, std::max(1.f, scale));

    // Left circular progress ring (warm brass-gold #D8B478).
    const float ringCx = pad + 17.f * scale;
    const float ringCy = pad + pillH * 0.5f;
    const float ringRadius = 7.2f * scale;
    const float strokeW = 2.1f * scale;

    if (phase == Phase::Launching) {
      brush->SetColor(D2D1::ColorF(0xD8 / 255.f, 0xB4 / 255.f, 0x78 / 255.f,
                                   (0.16f + 0.14f * pulse) * alpha));
      target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ringCx, ringCy),
                                        ringRadius + (1.4f + 1.2f * pulse) * scale,
                                        ringRadius + (1.4f + 1.2f * pulse) * scale),
                          brush);
    }

    // Track ring.
    brush->SetColor(D2D1::ColorF(0x3D / 255.f, 0x37 / 255.f, 0x2E / 255.f, 0.95f * alpha));
    target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ringCx, ringCy), ringRadius, ringRadius), brush,
                        strokeW);

    // Active progress arc.
    drawArc(ringCx, ringCy, ringRadius, -90.f, progress * 360.f, strokeW,
            D2D1::ColorF(0xD8 / 255.f, 0xB4 / 255.f, 0x78 / 255.f, alpha));

    // Inner warm dot when launching.
    if (phase == Phase::Launching) {
      brush->SetColor(D2D1::ColorF(0xE8 / 255.f, 0xCB / 255.f, 0x97 / 255.f,
                                   (0.65f + 0.35f * pulse) * alpha));
      target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ringCx, ringCy), 2.5f * scale, 2.5f * scale),
                          brush);
    }

    // Stationery label matching the immersive editor palette (#EBE3D4).
    const wchar_t *label = japaneseUi ? L"没入編集" : L"沉浸写作";
    const D2D1_RECT_F textRect = D2D1::RectF(
        pad + 31.f * scale, pad + 0.5f * scale, pad + pillW - 10.f * scale, pad + pillH);
    brush->SetColor(D2D1::ColorF(0xEB / 255.f, 0xE3 / 255.f, 0xD4 / 255.f, alpha));
    target->DrawTextW(label, static_cast<UINT32>(wcslen(label)), textFormat, textRect, brush);

    if (FAILED(target->EndDraw())) {
      target.reset();
      brush.reset();
      return false;
    }

    POINT pos{basePosition.x, basePosition.y + static_cast<LONG>(std::lround(yShift))};
    SIZE sz{dibWidth, dibHeight};
    POINT origin{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window, nullptr, &pos, &sz, memDc, &origin, 0, &blend, ULW_ALPHA) !=
           FALSE;
  }

  void beginFadeOut(ULONGLONG now) {
    if (phase == Phase::Hidden || phase == Phase::FadingOut)
      return;
    if (!animateMotion) {
      hide();
      return;
    }
    const float enterT =
        std::clamp(static_cast<float>(now >= shownTick ? now - shownTick : 0) /
                       static_cast<float>(enterFadeMs),
                   0.f, 1.f);
    fadeStartAlpha = std::max(0.15f, easeOutCubic(enterT));
    phase = Phase::FadingOut;
    fadeOutTick = now;
  }

  void tick() {
    if (!window || phase == Phase::Hidden) {
      hide();
      return;
    }
    const ULONGLONG now = GetTickCount64();
    if (phase == Phase::Holding && now >= holdStartTick && now - holdStartTick >= 3000) {
      hide();
      return;
    }
    if (phase == Phase::Launching) {
      if (isImmersiveEditorForeground() ||
          (now >= launchTick && now - launchTick >= launchMaxMs)) {
        beginFadeOut(now);
      }
    }
    if (!renderFrame(now)) {
      hide();
      return;
    }
  }

  void onDestroyed() {
    window = nullptr;
    phase = Phase::Hidden;
    releaseSurface();
  }

  static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
      SetWindowLongPtrW(
          hwnd, GWLP_USERDATA,
          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams));
    }
    auto self = reinterpret_cast<ImmersiveCue *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_TIMER && wp == animTimer && self) {
      self->tick();
      return 0;
    }
    if (msg == WM_NCHITTEST)
      return HTTRANSPARENT;
    if (msg == WM_NCDESTROY && self)
      self->onDestroyed();
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  bool showInternal(HMODULE module, RECT anchor, HWND owner, bool jaUi, Phase initialPhase,
                    ULONGLONG holdStartMs) {
    hide();
    const bool hasAnchor =
        anchor.left != 0 || anchor.top != 0 || anchor.right != 0 || anchor.bottom != 0;
    if (!hasAnchor) {
      POINT pt{};
      if (GetCursorPos(&pt))
        anchor = RECT{pt.x, pt.y, pt.x, pt.y};
    }
    HMONITOR targetMonitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor{sizeof(monitor)};
    if (!targetMonitor || !GetMonitorInfoW(targetMonitor, &monitor))
      return false;

    const UINT dpi = dpiForMonitorOrWindow(targetMonitor, owner);
    const float scale = static_cast<float>(dpi ? dpi : 96) / 96.f;
    japaneseUi = jaUi;
    animateMotion = clientAreaAnimationsEnabled();
    cachedDpi = 0; // Force format refresh for DPI / UI language.
    if (!ensureFormat(dpi))
      return false;

    const int width = static_cast<int>(std::lround(112.f * scale));
    const int height = static_cast<int>(std::lround(40.f * scale));
    pillSize = SIZE{width, height};
    const int gap = MulDiv(8, dpi, 96);
    basePosition = computePillPosition(anchor, monitor.rcWork, pillSize, gap);

    WNDCLASSW wc{};
    wc.hInstance = module;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"Finput.ImmersiveCue";
    RegisterClassW(&wc);

    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                                 WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                             wc.lpszClassName, nullptr, WS_POPUP, basePosition.x, basePosition.y,
                             pillSize.cx, pillSize.cy, owner, nullptr, module, this);
    if (!window)
      return false;

    const ULONGLONG now = GetTickCount64();
    phase = initialPhase;
    holdStartTick = holdStartMs ? holdStartMs : now;
    shownTick = now;
    launchTick = now;

    if (!renderFrame(now) || !SetTimer(window, animTimer, animIntervalMs, nullptr)) {
      hide();
      return false;
    }
    ShowWindow(window, SW_SHOWNOACTIVATE);
    return true;
  }

public:
  ~ImmersiveCue() { hide(); }

  bool isActive() const { return window != nullptr && phase != Phase::Hidden; }
  bool isLaunching() const { return window != nullptr && phase == Phase::Launching; }

  void showHolding(HMODULE module, RECT anchor, HWND owner, bool jaUi, ULONGLONG holdStartMs) {
    showInternal(module, anchor, owner, jaUi, Phase::Holding, holdStartMs);
  }

  void beginLaunching(HMODULE module, RECT anchor, HWND owner, bool jaUi) {
    const ULONGLONG now = GetTickCount64();
    if (window && phase == Phase::Holding) {
      phase = Phase::Launching;
      launchTick = now;
      renderFrame(now);
      return;
    }
    showInternal(module, anchor, owner, jaUi, Phase::Launching, now);
  }

  void cancelHold() {
    if (phase == Phase::Holding)
      hide();
  }

  void onFocusLost() {
    if (phase == Phase::Holding) {
      hide();
    } else if (phase == Phase::Launching && isImmersiveEditorForeground()) {
      beginFadeOut(GetTickCount64());
    }
  }

  void hide() {
    phase = Phase::Hidden;
    if (window) {
      KillTimer(window, animTimer);
      DestroyWindow(window);
      window = nullptr;
    }
    releaseSurface();
  }
};
