#pragma once
#include "common.hpp"
#include "emoji_bmp.hpp"
#include "studio_view.hpp"
#include "theme_runtime.hpp"
#include <d2d1_1.h>
#include <dwrite.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>

struct CandidatePalette {
  COLORREF background, ink, soft, tint, line, mark;
};

// The settings program writes every color for each scheme. These neutral colors
// only cover a missing or damaged appearance.ini.
inline CandidatePalette defaultCandidatePalette(bool dark) {
  return dark ? CandidatePalette{RGB(32, 32, 32), RGB(255, 255, 255),
                                 RGB(160, 160, 160), RGB(64, 64, 64),
                                 RGB(96, 96, 96), RGB(160, 160, 160)}
              : CandidatePalette{RGB(255, 255, 255), RGB(0, 0, 0),
                                 RGB(96, 96, 96), RGB(229, 229, 229),
                                 RGB(173, 173, 173), RGB(96, 96, 96)};
}

// One #RRGGBB color as the settings program writes it.
inline COLORREF parseColor(const wchar_t *text, COLORREF fallback) {
  if (wcslen(text) != 7 || text[0] != L'#')
    return fallback;
  unsigned value = 0;
  for (int i = 1; i < 7; ++i) {
    int digit = text[i] >= L'0' && text[i] <= L'9'   ? text[i] - L'0'
                : text[i] >= L'A' && text[i] <= L'F' ? text[i] - L'A' + 10
                : text[i] >= L'a' && text[i] <= L'f' ? text[i] - L'a' + 10
                                                     : -1;
    if (digit < 0)
      return fallback;
    value = value * 16 + digit;
  }
  return RGB((value >> 16) & 255, (value >> 8) & 255, value & 255);
}

inline D2D1_COLOR_F d2dColor(COLORREF rgb) {
  return D2D1::ColorF(GetRValue(rgb) / 255.f, GetGValue(rgb) / 255.f,
                      GetBValue(rgb) / 255.f, 1.f);
}

inline CandidatePalette readCandidatePalette(const Appearance &ui, bool dark) {
  auto palette = defaultCandidatePalette(dark);
  auto apply = [](const std::wstring &value, COLORREF &color) {
    if (!value.empty())
      color = parseColor(value.c_str(), color);
  };
  if (dark) {
    apply(ui.darkBackground, palette.background);
    apply(ui.darkInk, palette.ink);
    apply(ui.darkSoft, palette.soft);
    apply(ui.darkTint, palette.tint);
    apply(ui.darkLine, palette.line);
    apply(ui.darkMark, palette.mark);
  } else {
    apply(ui.lightBackground, palette.background);
    apply(ui.lightInk, palette.ink);
    apply(ui.lightSoft, palette.soft);
    apply(ui.lightTint, palette.tint);
    apply(ui.lightLine, palette.line);
    apply(ui.lightMark, palette.mark);
  }
  return palette;
}

inline CandidatePalette readCandidatePalette(const fs::path &ini, bool dark) {
  return readCandidatePalette(readAppearance(ini), dark);
}

// Gradient stops are comma-separated #RRGGBB colors.
inline std::vector<COLORREF> parseGradientStops(const std::wstring &text) {
  std::vector<COLORREF> stops;
  for (size_t start = 0; start < text.size();) {
    size_t end = text.find(L',', start);
    if (end == std::wstring::npos)
      end = text.size();
    std::wstring token = text.substr(start, end - start);
    COLORREF stop = parseColor(token.c_str(), CLR_INVALID);
    if (stop != CLR_INVALID)
      stops.push_back(stop);
    start = end + 1;
  }
  return stops;
}

inline bool isHalfwidthAsciiSymbol(wchar_t c) {
  return (c >= 0x21 && c <= 0x2F) || // ! .. /
         (c >= 0x3A && c <= 0x40) || // : .. @
         (c >= 0x5B && c <= 0x60) || // [ .. `
         (c >= 0x7B && c <= 0x7E) || // { .. ~
         c == 0x00A5;                // ¥ (halfwidth/Latin-1 yen vs ￥ U+FFE5)
}

inline bool hasFullwidthDigit(const std::wstring &word) {
  for (wchar_t c : word)
    if (c >= 0xFF10 && c <= 0xFF19)
      return true;
  return false;
}

inline bool halfwidthBadgeWord(const std::wstring &word, bool menuHasFullwidthDigits) {
  if (word.empty())
    return false;
  bool allSymbol = true, hasDigit = false, hasLetter = false;
  for (wchar_t c : word) {
    if (!isHalfwidthAsciiSymbol(c))
      allSymbol = false;
    if (c >= L'0' && c <= L'9')
      hasDigit = true;
    else if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'))
      hasLetter = true;
  }
  if (allSymbol)
    return true;
  return menuHasFullwidthDigits && hasDigit && !hasLetter;
}

class CandidateWindow {
  friend struct CompositionTest;
  // Factories must outlive all dependent Direct2D / DirectWrite resources.
  Ptr<ID2D1Factory> drawing;
  Ptr<ID2D1RoundedRectangleGeometry> waveClip, outerClip;
  Ptr<IDWriteFactory> writing;
  Ptr<IDWriteRenderingParams> grayscaleTextParams;
  Ptr<ID2D1StrokeStyle> roundStroke;
  Ptr<IDWriteTextFormat> mainFormat, smallFormat, emojiFormat, badgeFormat;
  Ptr<ID2D1DCRenderTarget> target;
  Ptr<ID2D1SolidColorBrush> brush;

  HWND window = nullptr, windowOwner = nullptr;
  HDC layeredDc = nullptr;
  HBITMAP layeredDib = nullptr;
  HGDIOBJ layeredOldBmp = nullptr;
  void *layeredBits = nullptr;
  int layeredW = 0, layeredH = 0;
  bool layeredWindow = false;
  bool hasPrompt = false, accentSelection = false;
  std::wstring promptText;
  static constexpr UINT_PTR gestureTimer = 5;
  std::vector<HANDLE> gestureProcesses;
  void releaseGestures() {
    for (auto handle : gestureProcesses) CloseHandle(handle);
    gestureProcesses.clear();
    if (window) KillTimer(window, gestureTimer);
  }
  Ptr<IDWriteTextFormat> mono, monoSmall;
  std::wstring headerStatus;
  int promptWidth = 0, statusWidth = 0, cursorWidth = 0, cursorLeft = 0;
  ULONGLONG inputTick = 0;
  bool cursorVisible = false;
  bool showPromptCursor() const {
    return hasPrompt && cursorLeft && (pinyinCaret < 0 || size_t(pinyinCaret) >= reading.size()) &&
           ((GetTickCount64() - inputTick) / 550) % 2 == 0;
  }
  IDWriteTextFormat *readingFormat(const std::wstring &value) const {
    return hasPrompt && !headerStatus.empty() && value.find_first_not_of(
        L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 '-.") == std::wstring::npos
        ? mono : mainFormat;
  }
  bool targetPremultiplied = false;
  int cardOffsetX = 0, cardOffsetY = 0, cardWidth = 0, cardHeight = 0;
  int winLeft = 0, winTop = 0, winWidth = 0, winHeight = 0;
  UINT fontDpi = 0;
  std::wstring fontName;
  int fontSize = defaultCandidateFontSize;
  bool horizontal = true;
  int lines = 1, perLine = 5;
  bool grid = false;
  int gridPages = 1, currentPage = 0, dotRows = 1;
  bool hasSurface = false;
  static constexpr UINT_PTR backgroundTimer = 1;
  static constexpr UINT_PTR ownerFocusTimer = 3;
  static constexpr UINT_PTR hourlyTimer = 4;
  std::shared_ptr<const std::wstring> hourlySource;
  UINT lastHour = 0;

  bool resolveDark() {
    if (darkMode == 1)
      return true;
    if (darkMode == 0)
      return false;
    if (!systemDarkLoaded) {
      DWORD light = 1, size = sizeof(light);
      systemDark = RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS && light == 0;
      systemDarkLoaded = true;
    }
    return systemDark;
  }

  void applyVisuals(const Appearance &ui) {
    foreground.reset();
    foregroundPainted = false;
    hasSurface = themeRuntime.hasActiveSurfaceShader();
    promptText = themeRuntime.hasActiveTheme() ? wide(themeRuntime.pack().getMeta("theme.prompt").c_str()) : L"";
    hasPrompt = !promptText.empty();
    accentSelection = themeRuntime.hasActiveTheme() && themeRuntime.pack().getBool("theme.accent_selection", false);
    lightColors = readCandidatePalette(ui, false);
    darkColors = readCandidatePalette(ui, true);
  }
  // An embedded editor can run on a different thread from its top-level
  // window. Its TSF focus notifications can lag behind a window switch.
  static bool needsOwnerFocusCheck(HWND owner) {
    return owner && GetWindowThreadProcessId(owner, nullptr) != GetCurrentThreadId();
  }
  static bool ownerInForeground(HWND owner) {
    HWND foreground = GetForegroundWindow();
    return foreground && IsWindow(owner) &&
           GetAncestor(owner, GA_ROOT) == GetAncestor(foreground, GA_ROOT);
  }
  struct ClickTarget {
    int index;
    bool segment;
    bool caret = false;
  };
  RECT readingBox{};
  int pinyinCaret = -1;
  bool suppressLeftUp = false;
  static constexpr UINT32 surfaceWidth = 144, surfaceHeight = 64;
  bool backgroundAnimating = false;
  UINT backgroundTimerMs = 0;
  ULONGLONG surfaceStartTick = 0;
  finputTheme::ThemeRuntime themeRuntime;
  uint64_t surfaceCachedStamp = 0;
  ULONGLONG surfaceLastRenderTick = 0;
  bool surfaceCacheValid = false;
  bool surfaceCachedDark = false;
  Ptr<ID2D1Bitmap> surfaceBitmap;
  Ptr<ID2D1Bitmap> foreground;
  bool foregroundPainted = false, foregroundDark = false;
  std::vector<std::shared_ptr<IDWriteTextLayout>> textLayouts;
  // Reuse unchanged labels across consecutive menus. Keep hit testing tied
  // to the current paint only, even when a redraw is deferred.
  struct LayoutSlot {
    std::wstring text;
    IDWriteTextFormat *format = nullptr;
    LONG width = 0, height = 0;
    std::shared_ptr<IDWriteTextLayout> layout;
  };
  std::vector<LayoutSlot> previousLabels;
  Ptr<ID2D1Layer> waveLayer;
  std::vector<uint32_t> surfacePixels;
  mutable std::unordered_map<std::wstring, int> measureCache[4];
  int firstCandidate = 0;
  UINT darkMode = 2; // 0 = light, 1 = dark, 2 = follow Windows apps
  bool systemDark = false, systemDarkLoaded = false;
  CandidatePalette lightColors = defaultCandidatePalette(false);
  CandidatePalette darkColors = defaultCandidatePalette(true);
  std::wstring reading;
  std::vector<std::wstring> words;
  std::vector<int> wordMarks;
  std::vector<RECT> boxes;
  std::vector<ReadingPart> parts;
  std::vector<RECT> partBoxes;
  std::vector<std::shared_ptr<IDWriteTextLayout>> partLayouts;
  StudioState studio;
  bool japaneseUi = false;
  StudioLayout studioLayout;
  int selected = 0, pad = 8, row = 30, header = 30;
  int halfwidthBadgeWidth = 0, completionBadgeWidth = 0, badgeHeight = 0, badgeGap = 0;
  bool menuHasFullwidthDigits = false;
  int radius = 14, regionRadius = 0, border = 2;

  static bool emojiWord(const std::wstring &word) {
    return !word.empty() && ((word[0] >= 0xd83c && word[0] <= 0xd83e) ||
        word.find(L'\ufe0f') != std::wstring::npos ||
        std::binary_search(std::begin(emojiBmp), std::end(emojiBmp) - 1, word[0]));
  }

  bool isCompletion(size_t index) const {
    return index < wordMarks.size() && wordMarks[index] == CompletionMark;
  }

  const wchar_t *completionBadge() const { return japaneseUi ? L"補完" : L"补全"; }

  int candidateBadgeWidth(size_t index) const {
    if (isCompletion(index)) return completionBadgeWidth;
    return halfwidthBadgeWord(words[index], menuHasFullwidthDigits) ? halfwidthBadgeWidth : 0;
  }

  bool ensureFactories() {
    if (!drawing && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, drawing.out())))
      return false;
    if (!writing && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown **>(writing.out()))))
      return false;
    if (!roundStroke) {
      auto strokeProps = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_FLAT,
          D2D1_LINE_JOIN_ROUND);
      if (FAILED(drawing->CreateStrokeStyle(&strokeProps, nullptr, 0, roundStroke.out())))
        return false;
    }
    if (!grayscaleTextParams) {
      Ptr<IDWriteRenderingParams> baseParams;
      if (SUCCEEDED(writing->CreateRenderingParams(baseParams.out()))) {
        writing->CreateCustomRenderingParams(
            baseParams->GetGamma(), baseParams->GetEnhancedContrast(), 0.0f,
            DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
            grayscaleTextParams.out());
      }
    }
    return true;
  }

  bool createFormat(const wchar_t *face, DWRITE_FONT_WEIGHT weight, float pxSize,
                    Ptr<IDWriteTextFormat> &out) {
    Ptr<IDWriteTextFormat> fmt;
    if (FAILED(writing->CreateTextFormat(face, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, pxSize, L"", fmt.out()))) {
      if (FAILED(writing->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
              DWRITE_FONT_STRETCH_NORMAL, pxSize, L"", fmt.out())))
        return false;
    }
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    Ptr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(writing->CreateEllipsisTrimmingSign(fmt, ellipsis.out()))) {
      DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      fmt->SetTrimming(&trimming, ellipsis);
    }
    out.keep(fmt);
    return true;
  }

  bool ensureTextFormats(UINT dpi, const std::wstring &requested, int points) {
    if (!ensureFactories())
      return false;
    if (!dpi)
      dpi = 96;
    if (fontDpi == dpi && fontName == requested && fontSize == points &&
        mainFormat && smallFormat && emojiFormat && badgeFormat && (!hasPrompt || (mono && monoSmall)))
      return true;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    if (requested == defaultCandidateFont)
      weight = DWRITE_FONT_WEIGHT_LIGHT;
    else if (requested == L"Noto Sans SC Medium")
      weight = DWRITE_FONT_WEIGHT_MEDIUM;
    const wchar_t *face = weight == DWRITE_FONT_WEIGHT_NORMAL ? requested.c_str() : L"Noto Sans SC";
    const float mainPx = points * static_cast<float>(dpi) / 72.f;
    Ptr<IDWriteTextFormat> main, small, emoji, badge;
    if (!createFormat(face, weight, mainPx, main) ||
        !createFormat(face, weight, mainPx * 0.75f, small) ||
        !createFormat(L"Segoe UI Emoji", DWRITE_FONT_WEIGHT_NORMAL, mainPx, emoji) ||
        !createFormat(face, weight, mainPx * 0.62f, badge))
      return false;
    previousLabels.clear();
    mono.reset();
    monoSmall.reset();
    if (hasPrompt) {
      Ptr<IDWriteFontCollection> fonts;
      UINT index = 0;
      BOOL found = FALSE;
      if (SUCCEEDED(writing->GetSystemFontCollection(fonts.out())))
        fonts->FindFamilyName(L"Cascadia Mono", &index, &found);
      const auto monoFace = found ? L"Cascadia Mono" : L"Consolas";
      if (!createFormat(monoFace, DWRITE_FONT_WEIGHT_NORMAL, mainPx, mono) ||
          !createFormat(monoFace, DWRITE_FONT_WEIGHT_NORMAL, mainPx * 0.75f, monoSmall))
        return false;
    }
    badge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    mainFormat.keep(main);
    smallFormat.keep(small);
    emojiFormat.keep(emoji);
    badgeFormat.keep(badge);
    fontName = requested;
    fontSize = points;
    fontDpi = dpi;
    for (auto &c : measureCache)
      c.clear();
    return true;
  }

  int measureText(IDWriteTextFormat *fmt, const std::wstring &s) const {
    if (!writing || !fmt || s.empty())
      return 0;
    const int slot = fmt == mainFormat ? 0 : (fmt == smallFormat ? 1 : (fmt == emojiFormat ? 2 : (fmt == badgeFormat ? 3 : -1)));
    if (slot >= 0) {
      auto &cache = measureCache[slot];
      auto it = cache.find(s);
      if (it != cache.end())
        return it->second;
      Ptr<IDWriteTextLayout> layout;
      if (FAILED(writing->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), fmt,
              1e6f, 1e6f, layout.out())))
        return 0;
      DWRITE_TEXT_METRICS metrics{};
      if (FAILED(layout->GetMetrics(&metrics)))
        return 0;
      const int w = static_cast<int>(std::ceil(metrics.widthIncludingTrailingWhitespace));
      if (cache.size() >= 512)
        cache.clear();
      cache.emplace(s, w);
      return w;
    }
    Ptr<IDWriteTextLayout> layout;
    if (FAILED(writing->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), fmt,
            1e6f, 1e6f, layout.out())))
      return 0;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics)))
      return 0;
    return static_cast<int>(std::ceil(metrics.widthIncludingTrailingWhitespace));
  }

  bool wantsAnimation() const {
    return hasPrompt || hasSurface || themeRuntime.hasActiveOverlay();
  }

  UINT desiredBackgroundTimerMs() const {
    int fps = 30;
    if (themeRuntime.hasActiveSurfaceShader() || themeRuntime.hasActiveOverlay())
      fps = themeRuntime.effectiveAnimationFps();
    return static_cast<UINT>(std::clamp(static_cast<int>(std::lround(1000.0 / std::clamp(fps, 1, 60))), 16, 1000));
  }

  void setBackgroundTimer(bool animate) {
    if (!animate) {
      if (backgroundAnimating) {
        KillTimer(window, backgroundTimer);
        backgroundAnimating = false;
        backgroundTimerMs = 0;
      }
      return;
    }
    const UINT ms = desiredBackgroundTimerMs();
    if (backgroundAnimating && backgroundTimerMs == ms)
      return;
    backgroundAnimating = SetTimer(window, backgroundTimer, ms, nullptr) != 0;
    backgroundTimerMs = backgroundAnimating ? ms : 0;
  }

  void releaseBackgroundBrushes() {
    themeRuntime.releaseDeviceResources();
    foreground.reset();
    surfaceBitmap.reset();
    surfaceCacheValid = false;
    waveLayer.reset();
    waveClip.reset();
    outerClip.reset();
  }

  bool ensureLayeredDib(int w, int h) {
    if (w <= 0 || h <= 0)
      return false;
    if (layeredDc && layeredDib && layeredW == w && layeredH == h)
      return true;
    releaseLayeredDib();
    HDC screen = GetDC(nullptr);
    if (!screen)
      return false;
    layeredDc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!layeredDc)
      return false;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    layeredDib = CreateDIBSection(layeredDc, &bmi, DIB_RGB_COLORS, &layeredBits, nullptr, 0);
    if (!layeredDib || !layeredBits) {
      releaseLayeredDib();
      return false;
    }
    layeredOldBmp = SelectObject(layeredDc, layeredDib);
    if (!layeredOldBmp || layeredOldBmp == HGDI_ERROR) {
      layeredOldBmp = nullptr;
      releaseLayeredDib();
      return false;
    }
    layeredW = w;
    layeredH = h;
    return true;
  }

  void releaseLayeredDib() {
    if (layeredDc && layeredOldBmp) {
      SelectObject(layeredDc, layeredOldBmp);
      layeredOldBmp = nullptr;
    }
    if (layeredDib) {
      DeleteObject(layeredDib);
      layeredDib = nullptr;
      layeredBits = nullptr;
    }
    if (layeredDc) {
      DeleteDC(layeredDc);
      layeredDc = nullptr;
    }
    layeredW = 0;
    layeredH = 0;
  }

  bool presentLayered(bool updatePosition) {
    if (!window || !layeredWindow || winWidth <= 0 || winHeight <= 0)
      return false;
    if (!ensureLayeredDib(winWidth, winHeight))
      return false;
    RECT area{0, 0, winWidth, winHeight};
    if (!paint(layeredDc, area))
      return false;
    POINT dstPt{winLeft, winTop};
    SIZE dstSize{winWidth, winHeight};
    POINT srcPt{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    BOOL ok = UpdateLayeredWindow(window, screen, updatePosition ? &dstPt : nullptr, &dstSize,
                                  layeredDc, &srcPt, 0, &blend, ULW_ALPHA);
    if (screen)
      ReleaseDC(nullptr, screen);
    return ok != FALSE;
  }

  void repaint() {
    if (!window)
      return;
    if (layeredWindow)
      presentLayered(false);
    else
      InvalidateRect(window, nullptr, FALSE);
  }

  bool ensureClipGeometry(Ptr<ID2D1RoundedRectangleGeometry> &clip,
                          const D2D1_ROUNDED_RECT &bounds) {
    if (clip) {
      D2D1_ROUNDED_RECT old{};
      clip->GetRoundedRect(&old);
      if (old.rect.left != bounds.rect.left || old.rect.top != bounds.rect.top ||
          old.rect.right != bounds.rect.right || old.rect.bottom != bounds.rect.bottom ||
          old.radiusX != bounds.radiusX)
        clip.reset();
    }
    return clip || SUCCEEDED(drawing->CreateRoundedRectangleGeometry(bounds, clip.out()));
  }

  bool drawSurface(const D2D1_ROUNDED_RECT &bounds, bool dark) {
    if (!waveLayer && FAILED(target->CreateLayer(nullptr, waveLayer.out())))
      return false;
    if (!ensureClipGeometry(waveClip, bounds))
      return false;
    if (!surfaceBitmap) {
      const auto props = D2D1::BitmapProperties(
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                            layeredWindow ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
          96.f, 96.f);
      if (FAILED(target->CreateBitmap(D2D1::SizeU(surfaceWidth, surfaceHeight), props, surfaceBitmap.out())))
        return false;
    }

    const ULONGLONG now = GetTickCount64();
    if (!surfaceStartTick)
      surfaceStartTick = now;
    const bool sameStyle = surfaceCacheValid && surfaceCachedDark == dark &&
                           surfaceCachedStamp == themeRuntime.stamp();
    const bool needRender = !sameStyle || (backgroundAnimating && (now - surfaceLastRenderTick >= 25));
    if (needRender) {
      const float time = backgroundAnimating ? static_cast<float>((now - surfaceStartTick) % 3600000ULL) * 0.001f : 0.f;
      surfacePixels.resize(surfaceWidth * surfaceHeight);
      if (!themeRuntime.renderSurface(surfacePixels.data(), surfaceWidth, surfaceHeight, time, dark, 0.72f, false))
        return false;
      if (FAILED(surfaceBitmap->CopyFromMemory(nullptr, surfacePixels.data(), surfaceWidth * sizeof(uint32_t))))
        return false;
      surfaceLastRenderTick = now;
      surfaceCachedDark = dark;
      surfaceCachedStamp = themeRuntime.stamp();
      surfaceCacheValid = true;
    }

    target->PushLayer(D2D1::LayerParameters(bounds.rect, waveClip), waveLayer);
    target->DrawBitmap(surfaceBitmap, bounds.rect, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    target->PopLayer();
    return true;
  }

  std::optional<ClickTarget> clickTarget(POINT p) const {
    if (studio.active && !studioLayout.chips.empty()) {
      return StudioView::hitTest<ClickTarget>(
          p, studio, studioLayout, pinyinCaret, static_cast<bool>(moveCaret),
          parts, partBoxes, partLayouts, boxes, firstCandidate);
    }
    if (pinyinCaret >= 0 && moveCaret && PtInRect(&readingBox, p) &&
        !textLayouts.empty() && textLayouts.front()) {
      BOOL trailing = FALSE, inside = FALSE;
      DWRITE_HIT_TEST_METRICS hit{};
      if (SUCCEEDED(textLayouts.front()->HitTestPoint(float(p.x - readingBox.left),
            float(p.y - readingBox.top), &trailing, &inside, &hit)) && inside)
        return ClickTarget{int(hit.textPosition + (trailing ? hit.length : 0)), false, true};
    }
    int offset = 0;
    for (size_t i = 0; i < partBoxes.size(); ++i) {
      if (parts[i].unit >= 0 && PtInRect(&partBoxes[i], p)) {
        // The underline remains a boundary handle. The letters above it
        // address the same concatenated reading as the host composition.
        const auto &box = partBoxes[i];
        if (pinyinCaret >= 0 && moveCaret && partLayouts[i] &&
            p.y < box.bottom - std::max(3, pad / 2)) {
          BOOL trailing = FALSE, inside = FALSE;
          DWRITE_HIT_TEST_METRICS hit{};
          if (SUCCEEDED(partLayouts[i]->HitTestPoint(float(p.x - box.left), float(p.y - box.top),
                                                    &trailing, &inside, &hit)))
            return ClickTarget{offset + int(hit.textPosition + (trailing ? hit.length : 0)), false, true};
        }
        return ClickTarget{parts[i].unit, true};
      }
      offset += static_cast<int>(parts[i].text.size());
    }
    for (size_t i = 0; i < boxes.size(); ++i)
      if (PtInRect(&boxes[i], p))
        return ClickTarget{firstCandidate + static_cast<int>(i), false};
    return std::nullopt;
  }

  void activateClick(ClickTarget click) {
    if (click.caret)
      moveCaret(click.index);
    else if (click.segment)
      segment(click.index);
    else
      choose(click.index, grid);
  }

  static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = (CandidateWindow *)GetWindowLongPtrW(w, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
      self = (CandidateWindow *)((CREATESTRUCT *)lp)->lpCreateParams;
      SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)self);
    }
    if (!self)
      return DefWindowProcW(w, msg, wp, lp);
    if (msg == WM_NCDESTROY) {
      self->suppressLeftUp = false;
      self->releaseLayeredDib();
      self->layeredWindow = false;
      self->window = nullptr;
      self->windowOwner = nullptr;
      self->regionRadius = 0;
      self->backgroundAnimating = false;
    }
    if (msg == WM_NCHITTEST && self->layeredWindow) {
      POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
      ScreenToClient(w, &pt);
      if (pt.x < self->cardOffsetX || pt.x >= self->cardOffsetX + self->cardWidth ||
          pt.y < self->cardOffsetY || pt.y >= self->cardOffsetY + self->cardHeight)
        return HTTRANSPARENT;
      return HTCLIENT;
    }
    if (msg == WM_MOUSEACTIVATE)
      return MA_NOACTIVATE;
    if (msg == WM_ERASEBKGND)
      return 1;
    if (msg == WM_SETTINGCHANGE) {
      if (self->darkMode == 2)
        self->systemDarkLoaded = false;
      if (self->visible())
        self->repaint();
    }
    if (msg == WM_TIMER && wp == gestureTimer) {
      auto &pending = self->gestureProcesses;
      auto done = std::remove_if(pending.begin(), pending.end(), [](HANDLE process) {
        if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) return false;
        CloseHandle(process);
        return true;
      });
      if (done == pending.end()) return 0;
      pending.erase(done, pending.end());
      if (pending.empty()) KillTimer(w, gestureTimer);
      if (self->visible() && self->reloadTheme) {
        auto ui = self->reloadTheme();
        self->themeRuntime.syncWithAppearance(ui);
        self->applyVisuals(ui);
        self->setBackgroundTimer(self->wantsAnimation());
        self->repaint();
      }
      return 0;
    }
    if (msg == WM_TIMER && wp == backgroundTimer) {
      if (self->visible() && (!self->windowOwner || !IsIconic(self->windowOwner))) {
        if (self->hasSurface || self->themeRuntime.hasActiveOverlay() ||
            self->cursorVisible != self->showPromptCursor())
          self->repaint();
      } else
        self->setBackgroundTimer(false);
      return 0;
    }
    if (msg == WM_TIMER && wp == hourlyTimer &&
        (self->hourlySource || self->themeRuntime.pack().getInt("effect_seed", 0) > 0)) {
      const UINT hour = appearanceHour();
      if (hour != self->lastHour) {
        self->lastHour = hour;
        self->textLayouts.clear();
        Appearance ui = self->reloadTheme ? self->reloadTheme()
                        : (self->hourlySource ? parseAppearance(*self->hourlySource, hour) : Appearance{});
        self->themeRuntime.syncWithAppearance(ui);
        self->applyVisuals(ui);
        self->setBackgroundTimer(self->wantsAnimation());
        self->repaint();
      }
      return 0;
    }
    if (msg == WM_TIMER && wp == ownerFocusTimer) {
      if (!ownerInForeground(self->windowOwner))
        self->hide();
      return 0;
    }
    if (msg == WM_PAINT) {
      PAINTSTRUCT ps;
      auto dc = BeginPaint(w, &ps);
      if (!self->layeredWindow) {
        RECT area{};
        GetClientRect(w, &area);
        self->paint(dc, area);
      }
      EndPaint(w, &ps);
      return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
      self->suppressLeftUp = false;
    }
    if ((msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK) && self->visible()) {
      const bool right = msg == WM_RBUTTONDBLCLK;
      if (!self->themeGesture || !self->themeRuntime.handlesDoubleClick(right)) return 0;
      if (!right && self->clickTarget({(short)LOWORD(lp), (short)HIWORD(lp)})) return 0;
      if (!right) self->suppressLeftUp = true;
      if (auto handle = self->themeGesture(self->themeRuntime.pack().getMeta("theme.id"), right)) {
        self->gestureProcesses.push_back(handle);
        SetTimer(w, gestureTimer, 50, nullptr);
      }
      return 0;
    }
    if (msg == WM_LBUTTONUP) {
      if (std::exchange(self->suppressLeftUp, false) || !self->visible())
        return 0;
      if (auto click = self->clickTarget({(short)LOWORD(lp), (short)HIWORD(lp)})) {
        self->activateClick(*click);
      }
      return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
  }

  bool paint(HDC dc, RECT area) {
    if (!dc || area.right <= area.left || area.bottom <= area.top)
      return false;
    if (!ensureTextFormats(fontDpi ? fontDpi : 96,
                           fontName.empty() ? defaultCandidateFont : fontName, fontSize))
      return false;
    const bool useAlpha = layeredWindow;
    if (target && targetPremultiplied != useAlpha) {
      brush.reset();
      releaseBackgroundBrushes();
      target.reset();
    }
    if (!target) {
      auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                            useAlpha ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE));
      if (FAILED(drawing->CreateDCRenderTarget(&props, target.out())))
        return false;
      targetPremultiplied = useAlpha;
      // Nothing created on the previous target may outlive it.
      releaseBackgroundBrushes();
    }
    if (!brush && FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0u), brush.out()))) {
      releaseBackgroundBrushes();
      target.reset();
      return false;
    }
    if (FAILED(target->BindDC(dc, &area)))
      return false;
    // Layouts use physical pixels directly, so keep 1 DIP == 1 physical pixel.
    target->SetDpi(96.f, 96.f);
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const bool grayscale = useAlpha || hasSurface || hasPrompt;
    target->SetTextAntialiasMode(grayscale ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE
                                          : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    target->SetTextRenderingParams(grayscale ? static_cast<IDWriteRenderingParams *>(grayscaleTextParams) : nullptr);

    const bool dark = resolveDark();
    const auto &colors = dark ? darkColors : lightColors;
    const float width = static_cast<float>(area.right - area.left);
    const float height = static_cast<float>(area.bottom - area.top);
    const float dpiScale = static_cast<float>(fontDpi ? fontDpi : 96) / 96.f;

    const float cardL = useAlpha ? static_cast<float>(cardOffsetX) : 0.f;
    const float cardT = useAlpha ? static_cast<float>(cardOffsetY) : 0.f;
    const float cardR = useAlpha && cardWidth > 0 ? cardL + static_cast<float>(cardWidth) : width;
    const float cardB = useAlpha && cardHeight > 0 ? cardT + static_cast<float>(cardHeight) : height;
    const D2D1_RECT_F cardRect = D2D1::RectF(cardL, cardT, cardR, cardB);

    target->BeginDraw();
    if (useAlpha)
      target->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

    const auto &pack = themeRuntime.pack();
    const auto accent = parseColor(wide(pack.getMeta(dark ? "dark.accent" : "light.accent").c_str()).c_str(), colors.mark);
    const auto onAccent = parseColor(wide(pack.getMeta(dark ? "dark.onaccent" : "light.onaccent").c_str()).c_str(), colors.background);
    const float b = static_cast<float>(border);
    const float inset = b;
    const float rInner = std::max(0.f, radius - inset);
    const auto interior = D2D1::RoundedRect(
        D2D1::RectF(cardL + inset, cardT + inset, cardR - inset, cardB - inset), rInner, rInner);
    if (useAlpha && themeRuntime.hasActiveTheme()) {
      auto shadow = pack.getMeta(dark ? "theme.dark_shadow" : "theme.light_shadow");
      if (!shadow.empty()) {
        bool glow = shadow == "glow";
        auto tint = d2dColor(accent);
        tint.a = glow ? 0.09f : 0.85f;
        brush->SetColor(tint);
        for (int ring = glow ? 4 : 1; ring > 0; --ring) {
          float expand = glow ? ring * 1.5f * dpiScale : 0.f;
          float shift = glow ? 0.f : 4.f * dpiScale;
          auto rect = D2D1::RectF(cardL + shift - expand, cardT + shift - expand,
                                  cardR + shift + expand, cardB + shift + expand);
          target->FillRoundedRectangle(D2D1::RoundedRect(rect, radius + expand, radius + expand), brush);
        }
      }
    }
    if (border > 0) {
      brush->SetColor(d2dColor(colors.line));
      if (useAlpha)
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, float(radius), float(radius)), brush);
      else
        target->FillRectangle(cardRect, brush);
    }
    if (!hasSurface || !drawSurface(interior, dark)) {
      brush->SetColor(d2dColor(colors.background));
      target->FillRoundedRectangle(interior, brush);
    }

    const bool hasLuaBg = themeRuntime.hasActiveOverlay("background");
    const bool hasLuaFg = themeRuntime.hasActiveOverlay("foreground");
    const bool hasLuaOverhang = themeRuntime.hasActiveOverlay("overhang") && themeRuntime.overhangHeight() > 0.f;
    const bool hasLuaAmbient = themeRuntime.hasActiveOverlay("ambient");
    if (hasLuaBg || hasLuaFg || (hasLuaOverhang && useAlpha) || (hasLuaAmbient && useAlpha)) {
      const ULONGLONG now = GetTickCount64();
      if (!surfaceStartTick)
        surfaceStartTick = now;
      const float effectTime = backgroundAnimating ? static_cast<float>((now - surfaceStartTick) % 3600000ULL) * 0.001f : 0.f;
      const float cardWDip = (cardR - cardL) / dpiScale;
      const float cardHDip = (cardB - cardT) / dpiScale;
      const float radiusDip = static_cast<float>(radius) / dpiScale;
      auto runLuaLayer = [&](const char *layerName, float ox, float oy, float wDip, float hDip,
                             float cxDip, float cyDip, float cwDip, float chDip, bool clipCard) {
        finputTheme::OverlayDrawContext octx;
        octx.width = wDip;
        octx.height = hDip;
        octx.scale = dpiScale;
        octx.time = effectTime;
        octx.alpha = 1.f;
        octx.dark = dark;
        octx.layer = layerName;
        octx.lang = japaneseUi ? "ja" : "zh";
        octx.originX = ox;
        octx.originY = oy;
        octx.cardX = cxDip;
        octx.cardY = cyDip;
        octx.cardWidth = cwDip;
        octx.cardHeight = chDip;
        octx.cornerRadius = radiusDip;
        if (clipCard && (waveLayer || SUCCEEDED(target->CreateLayer(nullptr, waveLayer.out()))) &&
            ensureClipGeometry(waveClip, interior)) {
          target->PushLayer(D2D1::LayerParameters(interior.rect, waveClip), waveLayer);
          themeRuntime.renderOverlay(drawing, target, writing, brush, octx);
          target->PopLayer();
        } else {
          themeRuntime.renderOverlay(drawing, target, writing, brush, octx);
        }
      };
      if (hasLuaBg)
        runLuaLayer("background", cardL, cardT, cardWDip, cardHDip, 0.f, 0.f, cardWDip, cardHDip, true);
      if (hasLuaFg)
        runLuaLayer("foreground", cardL, cardT, cardWDip, cardHDip, 0.f, 0.f, cardWDip, cardHDip, true);
      if (hasLuaOverhang && useAlpha) {
        const float ohDip = themeRuntime.overhangHeight();
        runLuaLayer("overhang", cardL, cardT - ohDip * dpiScale, cardWDip, ohDip, 0.f, 0.f, cardWDip, ohDip, false);
      }
      if (hasLuaAmbient && useAlpha) {
        runLuaLayer("ambient", 0.f, 0.f, width / dpiScale, height / dpiScale,
                    cardL / dpiScale, cardT / dpiScale, cardWDip, cardHDip, false);
      }
    }

    auto paintForeground = [&](ID2D1RenderTarget *target, ID2D1SolidColorBrush *brush) {
      size_t slot = 0;
      auto draw = [&](IDWriteTextFormat *fmt, const std::wstring &value, RECT r, COLORREF color) {
        if (!fmt || value.empty() || r.right <= r.left || r.bottom <= r.top)
          return;
        brush->SetColor(d2dColor(color));
        if (slot == textLayouts.size()) textLayouts.emplace_back();
        auto &layout = textLayouts[slot++];
        if (!layout) {
          if (previousLabels.size() < slot) previousLabels.resize(slot);
          auto &label = previousLabels[slot - 1];
          const LONG w = r.right - r.left, h = r.bottom - r.top;
          if (label.format != fmt || label.width != w || label.height != h || label.text != value) {
            Ptr<IDWriteTextLayout> created;
            if (FAILED(writing->CreateTextLayout(value.data(), static_cast<UINT32>(value.size()),
                  fmt, float(w), float(h), created.out()))) return;
            label = {value, fmt, w, h, created.detach()};
          }
          layout = label.layout;
        }
        target->DrawTextLayout(D2D1::Point2F(float(r.left), float(r.top)), layout.get(), brush,
                              D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
      };

      const int headOffsetX = useAlpha ? cardOffsetX : 0;
      const int headOffsetY = useAlpha ? cardOffsetY : 0;
      const int headRight = useAlpha && cardWidth > 0 ? cardOffsetX + cardWidth - pad : area.right - pad;
      RECT heading{headOffsetX + pad + pad / 2, headOffsetY + pad, headRight, headOffsetY + pad + header};
      auto drawCaret = [&](IDWriteTextLayout *layout, RECT box, int pos, COLORREF col = 0, bool useAccent = false) {
        FLOAT x = 0, y = 0;
        DWRITE_HIT_TEST_METRICS hit{};
        if (SUCCEEDED(layout->HitTestTextPosition(pos, FALSE, &x, &y, &hit))) {
          const float cx = std::min(float(box.right), float(box.left) + x);
          brush->SetColor(d2dColor(useAccent ? col : colors.soft));
          target->DrawLine(D2D1::Point2F(cx, box.top + y),
                           D2D1::Point2F(cx, box.top + y + hit.height), brush,
                           useAccent ? std::max(1.5f, 1.8f * dpiScale) : 1.5f);
        }
      };
      const bool studioActive = studio.active && !studio.clauses.empty() && !studioLayout.chips.empty();
      if (studioActive) {
        StudioView::paintHeaderAndRibbon(
            studioLayout, studio, target, brush, roundStroke,
            colors, dark, hasSurface, dpiScale, pad, cardL, cardR, inset,
            parts, partBoxes, partLayouts, textLayouts, slot, pinyinCaret,
            mainFormat, smallFormat, badgeFormat,
            d2dColor, draw, drawCaret,
            [this](IDWriteTextFormat *fmt, const std::wstring &s) { return measureText(fmt, s); });
      } else {
        if (parts.empty() || parts.front().kind == L'?') {
          if (!partBoxes.empty())
            heading.right = partBoxes.front().left - pad;
          heading.left += promptWidth;
          heading.right = std::min<LONG>(heading.right, headRight - statusWidth);
          draw(readingFormat(reading), reading, heading, hasPrompt ? colors.ink : colors.soft);
          readingBox = heading;
          if (pinyinCaret >= 0 && size_t(pinyinCaret) < reading.size() && slot && textLayouts.front())
            drawCaret(textLayouts.front().get(), heading, pinyinCaret);
        }
        int partEnd = 0;
        for (size_t i = 0; i < parts.size(); ++i) {
          int start = partEnd;
          partEnd += static_cast<int>(parts[i].text.size());
          RECT r = partBoxes[i];
          if (r.right <= r.left)
            continue;
          if (parts[i].kind == L'?') {
            draw(smallFormat, parts[i].text, r, (hasSurface || hasPrompt) ? colors.soft :
                 (dark ? RGB(163, 163, 163) : RGB(116, 116, 116)));
            continue;
          }
          const auto partSlot = slot;
          draw(readingFormat(parts[i].text), parts[i].text, r, parts[i].kind == L'-' ? colors.soft : colors.ink);
          if (pinyinCaret >= 0 && slot > partSlot && textLayouts[partSlot]) {
            if (parts[i].kind != L'=') partLayouts[i] = textLayouts[partSlot];
            if ((pinyinCaret > start || (pinyinCaret == 0 && !i)) && pinyinCaret <= partEnd &&
                size_t(pinyinCaret) < reading.size())
              drawCaret(textLayouts[partSlot].get(), r, pinyinCaret-start);
          }
          if (parts[i].kind == L'*') {
            brush->SetColor(d2dColor(colors.line));
            const float ulR = b * 0.5f;
            target->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.bottom) - b,
                                static_cast<float>(r.right), static_cast<float>(r.bottom)),
                    ulR, ulR),
                brush);
          }
        }
      }

      // Keep the reading at layout slot zero for hit testing.
      if (hasPrompt && !headerStatus.empty()) {
        RECT status{headRight - statusWidth + pad, heading.top, headRight, heading.bottom};
        draw(monoSmall, headerStatus, status, colors.soft);
        RECT prompt{headOffsetX + pad, heading.top, headOffsetX + pad + promptWidth, heading.bottom};
        draw(mono, promptText, prompt, colors.mark);
      }
      if (gridPages > 1) {
        const int columns = 1 + (gridPages - 1) / dotRows;
        const float left = cardR - pad - (columns - 1) * pad;
        const float middle = studioActive
            ? (float(studioLayout.ribbonRect.bottom) + float(studioLayout.keybarRect.top)) * 0.5f
            : (cardT + pad + header + cardB - pad) * 0.5f;
        for (int i = 0; i < gridPages; ++i) {
          const float x = left + (i / dotRows) * pad;
          const float y = middle + (i % dotRows - (dotRows - 1) * 0.5f) * pad;
          const bool active = i == currentPage;
          auto color = d2dColor(active ? colors.ink : colors.soft);
          color.a = active ? 1.f : 0.45f;
          brush->SetColor(color);
          const float r = pad * (active ? 0.32f : 0.22f);
          target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), brush);
        }
      }

      const float pillRadius = static_cast<float>(pad + 2) * 0.5f;
      for (size_t i = 0; i < words.size(); ++i) {
        RECT r = boxes[i];
        if ((int)i == selected) {
          const auto pillRect = D2D1::RoundedRect(
              D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top) + 1.f,
                          static_cast<float>(r.right), static_cast<float>(r.bottom) - 1.f),
              pillRadius, pillRadius);
          if (accentSelection) {
            brush->SetColor(d2dColor(accent));
            target->FillRoundedRectangle(pillRect, brush);
          } else {
            auto tintColor = d2dColor(colors.tint);
            if (hasSurface)
              tintColor.a = dark ? 0.78f : 0.72f;
            brush->SetColor(tintColor);
            target->FillRoundedRectangle(pillRect, brush);
          }
          if (studioActive) {
            brush->SetColor(d2dColor(colors.mark));
            const float barW = std::max(2.5f, 3.f * dpiScale);
            target->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(static_cast<float>(r.left) + 2.f, static_cast<float>(r.top) + 5.f,
                                static_cast<float>(r.left) + 2.f + barW, static_cast<float>(r.bottom) - 5.f),
                    barW * 0.5f, barW * 0.5f),
                brush);
          }
        }
        const bool invertItem = accentSelection && (int)i == selected;
        const COLORREF itemInk = invertItem ? onAccent : colors.ink;
        const COLORREF itemSoft = invertItem ? itemInk : colors.soft;
        const COLORREF itemMark = invertItem ? itemInk : colors.mark;
        r.left += pad;
        if (i < candidateDigits.size())
          draw(hasPrompt && monoSmall ? monoSmall : smallFormat, std::wstring(1, candidateDigits[i]), r, itemSoft);
        r.left += pad * 2;
        r.right -= pad;
        if (i < wordMarks.size() && wordMarks[i] && !isCompletion(i)) {
          const float cx = static_cast<float>(r.left) - pad * 0.5f;
          const float cy = (r.top + r.bottom) * 0.5f;
          const float mr = std::max(1.f, pad / 5.f);
          brush->SetColor(d2dColor(itemMark));
          const float strokeW = std::max(1.25f, pad / 6.f);
          if (wordMarks[i] == ModelWordMark) {
            const auto top = D2D1::Point2F(cx + mr, cy - 2.f * mr);
            const auto left = D2D1::Point2F(cx - mr, cy);
            const auto right = D2D1::Point2F(cx + mr, cy);
            const auto bottom = D2D1::Point2F(cx - mr, cy + 2.f * mr);
            target->DrawLine(top, left, brush, strokeW, roundStroke);
            target->DrawLine(left, right, brush, strokeW, roundStroke);
            target->DrawLine(right, bottom, brush, strokeW, roundStroke);
          } else if (wordMarks[i] == LearnedWordMark) {
            target->DrawLine(D2D1::Point2F(cx, cy + 2.f * mr),
                             D2D1::Point2F(cx, cy - 2.f * mr), brush, strokeW, roundStroke);
            target->DrawLine(D2D1::Point2F(cx - mr, cy - mr),
                             D2D1::Point2F(cx, cy - 2.f * mr), brush, strokeW, roundStroke);
            target->DrawLine(D2D1::Point2F(cx + mr, cy - mr),
                             D2D1::Point2F(cx, cy - 2.f * mr), brush, strokeW, roundStroke);
          } else {
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), mr, mr), brush);
          }
        }
        IDWriteTextFormat *wordFmt = emojiWord(words[i]) ? emojiFormat : mainFormat;
        RECT textRect = r;
        const int badgeWidth = candidateBadgeWidth(i);
        if (badgeWidth > 0 && r.right - r.left > badgeWidth + badgeGap) {
          const int wordW = measureText(wordFmt, words[i]);
          const int maxTextW = (r.right - r.left) - badgeWidth - badgeGap;
          const int usedTextW = std::min(wordW, maxTextW);
          textRect.right = r.left + usedTextW;
          const float bx = static_cast<float>(textRect.right + badgeGap);
          const float bh = static_cast<float>(badgeHeight);
          const float by = (r.top + r.bottom - bh) * 0.5f;
          const D2D1_RECT_F pill = D2D1::RectF(bx, by, bx + static_cast<float>(badgeWidth), by + bh);
          const float br = std::max(2.f, bh * 0.25f);
          auto bg = d2dColor(itemSoft);
          bg.a = dark ? 0.22f : 0.14f;
          brush->SetColor(bg);
          target->FillRoundedRectangle(D2D1::RoundedRect(pill, br, br), brush);
          auto borderCol = d2dColor(itemSoft);
          borderCol.a = dark ? 0.42f : 0.30f;
          brush->SetColor(borderCol);
          target->DrawRoundedRectangle(D2D1::RoundedRect(pill, br, br), brush, 1.f);
          RECT badgeRect{static_cast<LONG>(std::lround(pill.left)),
                         static_cast<LONG>(std::lround(pill.top)),
                         static_cast<LONG>(std::lround(pill.right)),
                         static_cast<LONG>(std::lround(pill.bottom))};
          draw(badgeFormat, isCompletion(i) ? completionBadge() : L"半", badgeRect, itemSoft);
        }
        draw(wordFmt, words[i], textRect, itemInk);
      }

      // Zone 4: Studio Micro Keybar
      if (studioActive) {
        StudioView::paintKeybar(
            studioLayout, target, brush,
            colors, dark, hasSurface, dpiScale, pad, cardL, cardR, inset,
            smallFormat, badgeFormat, d2dColor, draw,
            [this](IDWriteTextFormat *fmt, const std::wstring &s) { return measureText(fmt, s); });
      }
      if (previousLabels.size() > slot) previousLabels.resize(slot);
    };

    // Avoid allocating a surface for snapshots replaced before the next frame.
    if (foregroundDark != dark) foreground.reset();
    if (!foreground && foregroundPainted && backgroundAnimating) {
      Ptr<ID2D1BitmapRenderTarget> layer;
      Ptr<ID2D1SolidColorBrush> ink;
      const auto size = D2D1::SizeU(area.right - area.left, area.bottom - area.top);
      const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
      if (SUCCEEDED(target->CreateCompatibleRenderTarget(nullptr, &size, &format,
              D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, layer.out())) &&
          SUCCEEDED(layer->CreateSolidColorBrush(D2D1::ColorF(0u), ink.out()))) {
        layer->SetDpi(96, 96);
        layer->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        layer->SetTextRenderingParams(grayscaleTextParams);
        layer->BeginDraw();
        layer->Clear(D2D1::ColorF(0u, 0.f));
        paintForeground(layer, ink);
        if (SUCCEEDED(layer->EndDraw())) layer->GetBitmap(foreground.out());
      }
    }
    foregroundPainted = true;
    foregroundDark = dark;
    if (foreground) target->DrawBitmap(foreground);
    else paintForeground(target, brush);

    // Keep the blinking cursor independent of the cached text bitmap.
    cursorVisible = showPromptCursor();
    if (cursorVisible) {
      const float x = cardL + cursorLeft;
      const float bottom = cardT + pad + header * 0.81f;
      const float top = dark ? cardT + pad + header * 0.19f : bottom - 2.f * dpiScale;
      brush->SetColor(d2dColor(colors.mark));
      target->FillRectangle(D2D1::RectF(x, top, x + cursorWidth * 0.88f, bottom), brush);
    }

    HRESULT hr = target->EndDraw();
    if (FAILED(hr)) {
      brush.reset();
      releaseBackgroundBrushes();
      target.reset();
      return false;
    }
    return true;
  }

public:
  std::function<void(int)> segment;
  std::function<void(int)> moveCaret;
  std::function<void(int, bool)> choose;
  std::function<HANDLE(const std::string &, bool)> themeGesture;
  std::function<Appearance()> reloadTheme;
  ~CandidateWindow() {
    releaseGestures();
    themeRuntime.releaseDeviceResources();
    if (window)
      DestroyWindow(window);
    releaseLayeredDib();
  }
  void refreshThemePack(const std::shared_ptr<const finputTheme::ThemePack> &pack) {
    setThemePack(pack);
    setBackgroundTimer(wantsAnimation());
    repaint();
  }
  void setThemePack(const std::shared_ptr<const finputTheme::ThemePack> &pack) {
    if (pack && pack->valid) {
      if (!themeRuntime.isLoaded() || themeRuntime.stamp() != pack->stamp) {
        themeRuntime.loadPack(*pack);
        surfaceCacheValid = false;
      }
    } else if (themeRuntime.isLoaded()) {
      themeRuntime.reset();
      surfaceCacheValid = false;
    }
  }
  void hide() {
    releaseGestures();
    previousLabels.clear();
    if (window) {
      KillTimer(window, ownerFocusTimer);
      KillTimer(window, hourlyTimer);
    }
    suppressLeftUp = false;
    setBackgroundTimer(false);
    if (visible()) {
      ShowWindow(window, SW_HIDE);
      NotifyWinEvent(EVENT_OBJECT_IME_HIDE, window, OBJID_CLIENT, CHILDID_SELF);
    }
  }
  bool visible() const { return window && IsWindowVisible(window); }
  HWND handle() const { return window; }
  void show(HMODULE module, const Appearance &ui, const std::wstring &text,
            const std::vector<std::wstring> &candidates, const std::vector<int> &marks, int index,
            RECT caret, bool expanded = false, const std::vector<ReadingPart> &preview = {},
            HWND owner = nullptr, int pageCount = 1, int caretPosition = -1,
            const StudioState &studioState = {}, bool japaneseInput = false) {
    const bool checkOwner = needsOwnerFocusCheck(owner);
    if (text.empty() || (checkOwner && !ownerInForeground(owner))) {
      hide();
      return;
    }
    // Resolve plugin visibility before selecting the window class. Only a
    // layered HWND can display artwork outside the rounded card region.
    themeRuntime.syncWithAppearance(ui);
    const int overhangExtra = static_cast<int>(std::ceil(themeRuntime.overhangHeight()));
    const bool hasAmbient = themeRuntime.hasActiveOverlay("ambient");
    const bool hasShadow = themeRuntime.hasActiveTheme() &&
        (!themeRuntime.pack().getMeta("theme.light_shadow").empty() ||
         !themeRuntime.pack().getMeta("theme.dark_shadow").empty());
    const bool wantLayered = overhangExtra > 0 || hasAmbient || hasShadow;
    if (window && (!IsWindow(window) || windowOwner != owner || layeredWindow != wantLayered)) {
      hide();
      DestroyWindow(window);
      brush.reset();
      releaseBackgroundBrushes();
      target.reset();
      window = nullptr;
      windowOwner = nullptr;
      regionRadius = 0;
      layeredWindow = false;
    }
    if (!window) {
      WNDCLASSW wc{};
      // Keep the layered popup's transparent margins free of a rectangular system shadow.
      wc.style = wantLayered ? CS_DBLCLKS : (CS_DROPSHADOW | CS_DBLCLKS);
      wc.hInstance = module;
      wc.lpfnWndProc = proc;
      wc.lpszClassName = wantLayered ? L"Finput.Candidates.Layered" : L"Finput.Candidates";
      wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      RegisterClassW(&wc);
      const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST |
                            (wantLayered ? WS_EX_LAYERED : 0);
      window =
          CreateWindowExW(exStyle, wc.lpszClassName, L"Finput Candidates", WS_POPUP, 0,
                          0, 1, 1, owner, nullptr, module, this);
      if (!window && owner)
        window = CreateWindowExW(exStyle, wc.lpszClassName, L"Finput Candidates", WS_POPUP, 0,
                                 0, 1, 1, nullptr, nullptr, module, this);
      if (window) {
        windowOwner = owner;
        layeredWindow = wantLayered;
      }
    }
    if (!window)
      return;
    horizontal = ui.horizontal;
    japaneseUi = ui.japaneseUI == 1 ||
                 (ui.japaneseUI == 2 && PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE);
    const bool sameInput = hasPrompt && visible() && reading == text;
    if (!sameInput || caretPosition != pinyinCaret)
      inputTick = GetTickCount64();
    studio = studioState;
    studioLayout.clear();
    pinyinCaret = caretPosition;
    readingBox = {};
    textLayouts.clear();
    lines = ui.lines;
    perLine = ui.perLine;
    grid = expanded;
    darkMode = ui.darkMode;
    applyVisuals(ui);
    hourlySource = ui.hourlySource;
    lastHour = ui.hour;
    HMONITOR targetMonitor = MonitorFromRect(&caret, MONITOR_DEFAULTTONEAREST);
    UINT dpi = dpiForMonitorOrWindow(targetMonitor, window);
    auto scale = [dpi](int px) { return MulDiv(px, dpi, 96); };
    radius = themeRuntime.hasActiveTheme()
                 ? scale(static_cast<int>(std::round(themeRuntime.cornerRadius())))
                 : scale(14);
    border = themeRuntime.hasActiveTheme()
                 ? scale(static_cast<int>(std::round(themeRuntime.borderThickness())))
                 : scale(2);
    pad = scale(10);
    row = MulDiv(32 * ui.fontSize, dpi, 96 * defaultCandidateFontSize);
    header = MulDiv(26 * ui.fontSize, dpi, 96 * defaultCandidateFontSize);
    if (!ensureTextFormats(dpi, ui.font, ui.fontSize)) {
      hide();
      return;
    }
    badgeGap = std::max(scale(4), pad / 2);
    halfwidthBadgeWidth = std::max(scale(16), measureText(badgeFormat, L"半") + scale(6));
    completionBadgeWidth = measureText(badgeFormat, completionBadge()) + scale(6);
    badgeHeight = std::max(scale(14), static_cast<int>(std::ceil(ui.fontSize * static_cast<float>(dpi) / 72.f * 0.92f)));
    const auto badgeExtra = [this](size_t index) {
      const int width = candidateBadgeWidth(index);
      return width > 0 ? width + badgeGap : 0;
    };
    reading = text;
    words = candidates;
    menuHasFullwidthDigits = false;
    for (const auto &w : words) {
      if (hasFullwidthDigit(w)) {
        menuHasFullwidthDigits = true;
        break;
      }
    }
    wordMarks = marks;
    const CandidateGridLayout gridLayout = candidateGridLayout(ui);
    selected = grid ? index % gridLayout.size() : index;
    firstCandidate = grid ? index - selected : 0;
    gridPages = grid && !words.empty() ? pageCount : 1;
    currentPage = firstCandidate / gridLayout.size();
    headerStatus.clear();
    promptWidth = statusWidth = cursorWidth = cursorLeft = 0;
    if (hasPrompt && !(studio.active && !studio.clauses.empty() && !grid)) {
      headerStatus = japaneseInput ? L"JA" : L"ZH";
      if (gridPages > 1) {
        wchar_t pages[32]{};
        swprintf_s(pages, L" %02d/%02d", currentPage + 1, gridPages);
        headerStatus += pages;
      }
      cursorWidth = measureText(mono, L"M");
      promptWidth = measureText(mono, promptText) + pad / 2;
      statusWidth = measureText(monoSmall, headerStatus) + pad;
    }
    dotRows = std::min(gridPages, std::max(1, gridLayout.rows * row / pad));
    const int dotGutter = gridPages > 1 ? (1 + (gridPages - 1) / dotRows) * pad : 0;
    boxes.clear();

    MONITORINFO monitor{sizeof(MONITORINFO)};
    GetMonitorInfoW(targetMonitor, &monitor);
    auto work = monitor.rcWork;
    const int screen = (int)(work.right - work.left);
    // The reading and hints keep the old compact width. Multi-line cells may
    // grow past it so long words are not cut, but leave a fifth of the
    // monitor free and never get narrower than the old limit.
    const int headingLimit = std::min(screen - 2 * pad - dotGutter, scale(700));
    const int cellLimit =
        std::min(screen - 4 * pad, std::max(scale(700), screen * 4 / 5)) - dotGutter;
    const int topPad = pad;
    int x = pad, y = topPad + header, width = scale(104);
    const int readingWidth = measureText(readingFormat(text), text);
    const int tailWidth = cursorWidth + statusWidth;
    width = std::max(width, std::min(headingLimit, readingWidth + pad / 2 + promptWidth + tailWidth) + 2 * pad);
    parts = preview;
    partBoxes.assign(parts.size(), RECT{});
    partLayouts.assign(parts.size(), nullptr);
    int headX = pad + pad / 2 + promptWidth, focusX = 0;
    size_t hintStart = parts.size();
    while (hintStart && parts[hintStart - 1].kind == L'?')
      --hintStart;

    int height = 0;
    if (studio.active && !studio.clauses.empty() && !grid) {
      StudioView::measureAndPlace(
          studioLayout, studio, japaneseUi, ui, dpi, screen, pad, topPad, row, header,
          parts, hintStart, partBoxes, words, boxes, width, height, gridPages, currentPage, dotRows,
          mainFormat, smallFormat, badgeFormat, emojiFormat,
          [this](IDWriteTextFormat *fmt, const std::wstring &s) { return measureText(fmt, s); },
          scale, emojiWord, badgeExtra);
    } else {
      int partOffset = 0, cursorX = 0;
      for (size_t i = 0; i < hintStart; ++i) {
        const int partWidth = measureText(readingFormat(parts[i].text), parts[i].text);
        partBoxes[i] = {headX, topPad, headX + partWidth, topPad + header};
        headX += partWidth + pad / 2;
        if (parts[i].kind == L'*')
          focusX = headX;
        partOffset += static_cast<int>(parts[i].text.size());
        if (!cursorX && pinyinCaret >= 0 && pinyinCaret <= partOffset && size_t(pinyinCaret) < text.size())
          cursorX = headX;
      }
      if (cursorX) focusX = cursorX;
      std::vector<int> hintSizes(parts.size());
      int hintGroup = 0;
      for (size_t i = hintStart; i < parts.size(); ++i) {
        const int hintWidth = measureText(smallFormat, parts[i].text);
        hintSizes[i] = hintWidth;
        hintGroup += hintWidth + (i > hintStart ? pad / 2 : 0);
      }
      if (!parts.empty()) {
        int contentEnd = headX + tailWidth;
        if (hintGroup) {
          // Without a preview the reading uses its own heading, so reserve room
          // for both it and the right-aligned hints.
          if (parts.front().kind == L'?')
            contentEnd = std::max(contentEnd, pad + pad / 2 + promptWidth + readingWidth + tailWidth + pad);
          contentEnd += pad + hintGroup;
        }
        width = std::max(width, std::min(headingLimit, contentEnd) + pad);
      }
      int columns = 1, rows = 1;
      std::vector<int> cells, offsets;
      // A compact menu can keep its usual one-row or one-column flow, or wrap
      // into rows (horizontal) or columns (vertical) with the configured count.
      bool matrix = !grid && lines > 1 && (int)words.size() > perLine;
      if (grid || matrix) {
        if (grid || horizontal) {
          columns = grid ? gridLayout.columns : std::min(perLine, (int)words.size());
          rows = grid ? gridLayout.rows
                      : ((int)words.size() + columns - 1) / columns;
        } else {
          rows = std::min(perLine, (int)words.size());
          columns = ((int)words.size() + rows - 1) / rows;
        }
        // Size every column to its own widest word instead of the page's widest,
        // so one long candidate no longer squeezes the other cells.
        cells.assign(columns, scale(88));
        for (size_t i = 0; i < words.size(); ++i) {
          int column = grid || horizontal ? (int)i % columns : (int)i / rows;
          const int w = measureText(emojiWord(words[i]) ? emojiFormat : mainFormat, words[i]) + badgeExtra(i);
          cells[column] = std::max(cells[column], w + 4 * pad);
        }
        int total = 2 * pad;
        for (int cell : cells) total += cell;
        // Content that cannot fit the monitor falls back to equal, narrower
        // cells and keeps the trailing ellipsis.
        if (total > cellLimit) {
          int widest = 0;
          for (int cell : cells) widest = std::max(widest, cell);
          widest = std::min(widest, std::max(1, (cellLimit - 2 * pad) / columns));
          cells.assign(columns, widest);
        }
        offsets.resize(cells.size());
        int left = pad;
        for (size_t i = 0; i < cells.size(); ++i) {
          offsets[i] = left;
          left += cells[i];
        }
      }
      for (size_t i = 0; i < words.size(); i++) {
        if (grid || matrix) {
          int column, line;
          if (grid || horizontal) {
            column = (int)i % columns;
            line = (int)i / columns;
          } else {
            column = (int)i / rows;
            line = (int)i % rows;
          }
          x = offsets[column];
          y = topPad + header + line * row;
          boxes.push_back({x, y, x + cells[column], y + row});
          width = std::max(width, x + cells[column] + pad);
          continue;
        }
        const auto &s = words[i];
        int wordWidth = measureText(emojiWord(s) ? emojiFormat : mainFormat, s);
        if (emojiWord(s))
          wordWidth = std::max(wordWidth, scale(24));
        wordWidth += badgeExtra(i);
        int col = std::min(headingLimit, wordWidth + 4 * pad);
        if (horizontal && x > pad && x + col > headingLimit) {
          x = pad;
          y += row;
        }
        boxes.push_back({x, y, x + col, y + row});
        width = std::max(width, x + col + pad);
        if (horizontal)
          x += col;
        else
          y += row;
      }
      width += dotGutter;
      int hintLeft = width - pad - statusWidth;
      if (hintGroup) {
        int right = hintLeft - pad / 2;
        for (size_t i = parts.size(); i-- > hintStart;) {
          partBoxes[i] = {right - hintSizes[i], topPad, right, topPad + header};
          hintLeft = partBoxes[i].left;
          right -= hintSizes[i] + pad / 2;
        }
      }
      if (hintStart > 0) {
        const int availRight = (hintGroup ? std::max(pad, hintLeft - pad)
                                          : std::min(hintLeft, headingLimit)) - cursorWidth;
        int shift = std::max(0, focusX - availRight);
        for (size_t i = 0; i < hintStart; ++i) {
          partBoxes[i].left = std::max<LONG>(pad + promptWidth, partBoxes[i].left - shift);
          partBoxes[i].right = std::min<LONG>(availRight, partBoxes[i].right - shift);
        }
      }
      if (!headerStatus.empty()) {
        cursorLeft = hintStart ? partBoxes[hintStart - 1].right
                               : pad + pad / 2 + promptWidth + readingWidth;
        if (cursorLeft + cursorWidth > hintLeft - (hintGroup ? pad : 0))
          cursorLeft = 0;
      }
      for (auto &box : boxes)
        if (!grid && !matrix && !horizontal)
          box.right = width - pad;
      height = matrix ? topPad + header + rows * row + pad
                      : y + pad + ((grid || horizontal) && !words.empty() ? row : 0);
      if (gridPages > 1)
        height = std::max(height, topPad + header + dotRows * pad + pad);
    }

    cardWidth = width;
    cardHeight = height;
    const bool hasOverlayMargins = hasAmbient || overhangExtra > 0 || themeRuntime.hasActiveOverlay();
    const int marginSide = wantLayered ? scale(hasOverlayMargins ? 12 : 10) : 0;
    const int marginTop = wantLayered ? scale(std::max(hasOverlayMargins ? 18 : 8, 8 + overhangExtra)) : 0;
    const int marginBottom = wantLayered ? scale(hasOverlayMargins ? 16 : 12) : 0;
    cardOffsetX = marginSide;
    cardOffsetY = marginTop;
    if (cardOffsetX || cardOffsetY) {
      for (auto &pb : partBoxes)
        OffsetRect(&pb, cardOffsetX, cardOffsetY);
      for (auto &box : boxes)
        OffsetRect(&box, cardOffsetX, cardOffsetY);
      studioLayout.offset(cardOffsetX, cardOffsetY);
    }

    int cardLeft = std::clamp((int)caret.left, (int)work.left,
                              std::max((int)work.left, (int)work.right - cardWidth));
    const int gap = scale(4);
    const int artworkHeight = scale(overhangExtra);
    int cardTop = caret.bottom + gap + artworkHeight + cardHeight <= work.bottom
                      ? caret.bottom + gap + artworkHeight
                      : std::max((int)work.top + artworkHeight, (int)caret.top - gap - cardHeight);
    winLeft = cardLeft - cardOffsetX;
    winTop = cardTop - cardOffsetY;
    winWidth = cardWidth + marginSide * 2;
    winHeight = cardHeight + marginTop + marginBottom;

    RECT before{};
    GetWindowRect(window, &before);
    bool wasVisible = visible();
    const bool moved = before.left != winLeft || before.top != winTop ||
                       before.right != winLeft + winWidth || before.bottom != winTop + winHeight;
    // Repainting an already positioned topmost popup needs no z-order
    // transaction. UpdateLayeredWindow also supplies its own bounds.
    const bool needsShow = !wasVisible || !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST);
    if (layeredWindow) {
      presentLayered(true);
      if (needsShow)
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    } else {
      RECT previous;
      GetClientRect(window, &previous);
      if (previous.right != winWidth || previous.bottom != winHeight || regionRadius != radius) {
        auto region =
            CreateRoundRectRgn(0, 0, winWidth + 1, winHeight + 1, 2 * radius, 2 * radius);
        if (region && SetWindowRgn(window, region, FALSE))
          regionRadius = radius;
        else if (region)
          DeleteObject(region);
      }
      if (needsShow || moved)
        SetWindowPos(window, HWND_TOPMOST, winLeft, winTop, winWidth, winHeight,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    const bool shown = visible();
    if (shown && (hourlySource || themeRuntime.pack().getInt("effect_seed", 0) > 0))
      SetTimer(window, hourlyTimer, 1000, nullptr);
    else
      KillTimer(window, hourlyTimer);
    if (shown && checkOwner && !wasVisible)
      SetTimer(window, ownerFocusTimer, 150, nullptr);
    setBackgroundTimer(shown && wantsAnimation());
    if (shown) {
      if (!wasVisible)
        NotifyWinEvent(EVENT_OBJECT_IME_SHOW, window, OBJID_CLIENT, CHILDID_SELF);
      else if (moved)
        NotifyWinEvent(EVENT_OBJECT_IME_CHANGE, window, OBJID_CLIENT, CHILDID_SELF);
    }
    if (!layeredWindow)
      InvalidateRect(window, nullptr, FALSE);
  }
};
