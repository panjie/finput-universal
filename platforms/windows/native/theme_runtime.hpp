#pragma once
#include "theme_lua.hpp"
#include "theme_pack.hpp"
#include "theme/shader.hpp"
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace finputTheme {

inline std::vector<std::string> splitCsv(const std::string &csv) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos < csv.size()) {
    size_t c = csv.find(',', pos);
    if (c == std::string::npos) c = csv.size();
    std::string tok = csv.substr(pos, c - pos);
    while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
    while (!tok.empty() && tok.back() == ' ') tok.pop_back();
    if (!tok.empty()) out.push_back(std::move(tok));
    pos = c + 1;
  }
  return out;
}

inline bool parseMonthDay(const std::string &s, int &month, int &day) {
  if (s.size() != 5 || s[2] != '-') return false;
  if (!std::isdigit(static_cast<unsigned char>(s[0])) ||
      !std::isdigit(static_cast<unsigned char>(s[1])) ||
      !std::isdigit(static_cast<unsigned char>(s[3])) ||
      !std::isdigit(static_cast<unsigned char>(s[4])))
    return false;
  int m = (s[0] - '0') * 10 + (s[1] - '0');
  int d = (s[3] - '0') * 10 + (s[4] - '0');
  if (m < 1 || m > 12 || d < 1 || d > 31) return false;
  month = m;
  day = d;
  return true;
}

inline bool isDateInMonthDayRange(const SYSTEMTIME &st, int fromM, int fromD, int toM, int toD) {
  const int cur = static_cast<int>(st.wMonth) * 100 + static_cast<int>(st.wDay);
  const int start = fromM * 100 + fromD;
  const int end = toM * 100 + toD;
  if (start <= end)
    return cur >= start && cur <= end;
  return cur >= start || cur <= end; // Wraps across New Year (e.g. 12-28 .. 01-03)
}

class ThemeRuntime {
public:
  bool loadPack(const ThemePack &pack) {
    if (loaded && pack.valid && pack.stamp == loadedStamp)
      return true;
    reset();
    if (!pack.valid)
      return false;

    currentPack = pack;
    loadedStamp = pack.stamp;
    loaded = true;

    std::map<std::string, std::string> themeOptsStr, effectOptsStr;
    std::map<std::string, std::string> darkColors, lightColors;
    for (const auto &kv : pack.meta) {
      if (kv.first.size() > 4 && kv.first.compare(0, 4, "opt.") == 0) {
        std::string k = kv.first.substr(4);
        themeOptsStr[k] = kv.second;
        char *end = nullptr;
        float v = std::strtof(kv.second.c_str(), &end);
        if (end && end != kv.second.c_str() && std::isfinite(v))
          shaderOpts[k] = v;
        else if (kv.second == "true" || kv.second == "True")
          shaderOpts[k] = 1.f;
      } else if (kv.first.size() > 5 && kv.first.compare(0, 5, "eopt.") == 0) {
        effectOptsStr[kv.first.substr(5)] = kv.second;
      } else if (kv.first.size() > 5 && kv.first.compare(0, 5, "dark.") == 0) {
        darkColors[kv.first.substr(5)] = kv.second;
      } else if (kv.first.size() > 6 && kv.first.compare(0, 6, "light.") == 0) {
        lightColors[kv.first.substr(6)] = kv.second;
      }
    }

    if (pack.hasSurfaceShader()) {
      if (!shader.compile(pack.surfaceShader)) {
        appendError(shader.error());
        shaderDisabled = true;
      } else {
        shader.bindOptions(shaderOpts);
        shaderDisabled = false;
        shaderTimeoutStreak = 0;
      }
    }

    if (pack.hasThemeOverlay()) {
      auto layers = splitCsv(pack.getMeta("theme.overlay_layers"));
      if (!themeOverlay.load(pack.themeOverlayLua, layers, pack.themeAssets,
                             themeOptsStr, darkColors, lightColors)) {
        appendError(themeOverlay.error());
      }
    }

    if (pack.hasEffectOverlay()) {
      auto layers = splitCsv(pack.getMeta("effect.overlay_layers"));
      if (!effectOverlay.load(pack.effectOverlayLua, layers, pack.effectAssets,
                              effectOptsStr, darkColors, lightColors)) {
        appendError(effectOverlay.error());
      }
      int fm = 0, fd = 0, tm = 0, td = 0;
      if (parseMonthDay(pack.getMeta("effect.schedule_from"), fm, fd) &&
          parseMonthDay(pack.getMeta("effect.schedule_to"), tm, td)) {
        hasEffectSchedule = true;
        schedFromM = fm; schedFromD = fd;
        schedToM = tm; schedToD = td;
      }
    }

    return true;
  }

  void reset() {
    loaded = false;
    loadedStamp = 0;
    currentPack = ThemePack{};
    shader = ShaderProgram{};
    shaderOpts.clear();
    shaderDisabled = false;
    themeSuppressed = false;
    effectSuppressed = false;
    hasEffectSchedule = false;
    schedFromM = schedFromD = schedToM = schedToD = 0;
    shaderTimeoutStreak = 0;
    themeOverlay.close();
    effectOverlay.close();
    lastError.clear();
  }

  bool isEffectScheduledActive(const SYSTEMTIME &st) const {
    if (!hasEffectSchedule) return true;
    return isDateInMonthDayRange(st, schedFromM, schedFromD, schedToM, schedToD);
  }

  bool isEffectScheduledActive() const {
    if (!hasEffectSchedule) return true;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return isEffectScheduledActive(st);
  }

  // Reconcile pack state with appearance.ini in case appearance.ini was edited
  // directly without regenerating active_theme.fpack.
  void syncWithAppearance(const Appearance &ui) {
    themeSuppressed = false;
    effectSuppressed = false;
    if (!loaded) return;
    if (!ui.colorScheme.empty()) {
      std::string packId = currentPack.getMeta("theme.id");
      if (!packId.empty()) {
        std::wstring wideId(packId.begin(), packId.end());
        if (_wcsicmp(wideId.c_str(), ui.colorScheme.c_str()) != 0)
          themeSuppressed = true;
      }
    }
    if (!ui.effect.empty()) {
      if (_wcsicmp(ui.effect.c_str(), L"None") == 0) {
        effectSuppressed = true;
      } else if (currentPack.getInt("effect_seed", 0) == 0) {
        std::string effId = currentPack.getMeta("effect.id");
        if (!effId.empty()) {
          std::wstring wideEff(effId.begin(), effId.end());
          if (_wcsicmp(wideEff.c_str(), ui.effect.c_str()) != 0)
            effectSuppressed = true;
        }
      }
    }
  }

  void releaseDeviceResources() {
    themeOverlay.releaseBitmaps();
    effectOverlay.releaseBitmaps();
  }

  bool isLoaded() const { return loaded; }
  bool hasActiveTheme() const { return loaded && !themeSuppressed; }
  uint64_t stamp() const { return loadedStamp; }
  const ThemePack &pack() const { return currentPack; }
  const std::string &error() const { return lastError; }

  bool hasActiveSurfaceShader() const {
    return loaded && !themeSuppressed && shader.valid() && !shaderDisabled;
  }

  bool hasActiveOverlay(const std::string &layer = {}) const {
    if (!loaded) return false;
    return hasActiveThemeOverlay(layer) || hasActiveEffectOverlay(layer);
  }

  bool hasActiveThemeOverlay(const std::string &layer = {}) const {
    if (!loaded || themeSuppressed || !themeOverlay.isLoaded() || themeOverlay.isDisabled()) return false;
    return layer.empty() || themeOverlay.isActiveForLayer(layer);
  }

  bool hasActiveEffectOverlay(const std::string &layer = {}) const {
    if (!loaded || effectSuppressed || !effectOverlay.isLoaded() || effectOverlay.isDisabled()) return false;
    if (!isEffectScheduledActive()) return false;
    return layer.empty() || effectOverlay.isActiveForLayer(layer);
  }

  float cornerRadius() const {
    return (loaded && !themeSuppressed) ? std::clamp(currentPack.getFloat("theme.corner_radius", 14.f), 0.f, 28.f) : 14.f;
  }
  float borderThickness() const {
    return (loaded && !themeSuppressed) ? std::clamp(currentPack.getFloat("theme.border_thickness", 2.f), 0.f, 6.f) : 2.f;
  }
  bool handlesDoubleClick(bool right) const {
    return hasActiveTheme() && !currentPack.getMeta(right ? "theme.double_click_right" : "theme.double_click_left").empty();
  }
  float overhangHeight() const {
    if (!loaded) return 0.f;
    float a = hasActiveThemeOverlay("overhang") ? currentPack.getFloat("theme.overhang_height", 0.f) : 0.f;
    float b = hasActiveEffectOverlay("overhang") ? currentPack.getFloat("effect.overhang_height", 0.f) : 0.f;
    return std::clamp(std::max(a, b), 0.f, 32.f);
  }
  int surfaceFps() const {
    if (!hasActiveSurfaceShader()) return 30;
    return std::clamp(currentPack.getInt("theme.surface_fps", 30), 1, 60);
  }
  int overlayFps() const {
    if (!loaded) return 30;
    int fps = 0;
    if (hasActiveThemeOverlay())
      fps = std::max(fps, std::clamp(currentPack.getInt("theme.overlay_fps", 30), 1, 60));
    if (hasActiveEffectOverlay())
      fps = std::max(fps, std::clamp(currentPack.getInt("effect.fps", 30), 1, 60));
    return fps > 0 ? fps : 30;
  }
  int effectiveAnimationFps() const {
    if (!loaded) return 30;
    int fps = 0;
    if (hasActiveSurfaceShader())
      fps = std::max(fps, surfaceFps());
    if (hasActiveOverlay())
      fps = std::max(fps, overlayFps());
    return fps > 0 ? fps : 30;
  }

  bool renderSurface(uint32_t *outPixels, uint32_t width, uint32_t height,
                     float time, bool dark, float sheenScale, bool useCanvasGradient = false) {
    if (!hasActiveSurfaceShader() || !outPixels || width == 0 || height == 0)
      return false;
    ShaderUniforms u;
    u.width = static_cast<float>(width);
    u.height = static_cast<float>(height);
    u.time = time;
    u.dark = dark ? 1.f : 0.f;
    u.sheen = sheenScale;
    u.options = shaderOpts;

    const std::string p = dark ? "dark." : "light.";
    u.card = parseHexVec4(currentPack.getMeta(p + "background"), dark ? Vec4(0.15f, 0.15f, 0.18f, 1.f) : Vec4(1.f, 1.f, 1.f, 1.f));
    u.ink = parseHexVec4(currentPack.getMeta(p + "ink"), dark ? Vec4(1.f, 1.f, 1.f, 1.f) : Vec4(0.1f, 0.1f, 0.1f, 1.f));
    u.soft = parseHexVec4(currentPack.getMeta(p + "soft"), Vec4(0.5f, 0.5f, 0.5f, 1.f));
    u.accent = parseHexVec4(currentPack.getMeta(p + "accent"), Vec4(0.2f, 0.6f, 0.5f, 1.f));
    u.tint = parseHexVec4(currentPack.getMeta(p + "tint"), u.card);
    u.line = parseHexVec4(currentPack.getMeta(p + "line"), u.soft);
    u.mark = parseHexVec4(currentPack.getMeta(p + "mark"), u.accent);

    std::string gradCsv = useCanvasGradient ? currentPack.getMeta(p + "canvas_gradient") : "";
    if (gradCsv.empty()) gradCsv = currentPack.getMeta(p + "background_gradient");
    auto stops = parseHexListVec4(gradCsv);
    for (int i = 0; i < 6; ++i) {
      if (stops.size() >= 6) u.palette[i] = stops[i];
      else if (!stops.empty()) u.palette[i] = stops[static_cast<size_t>(i) * (stops.size() - 1) / 5];
      else u.palette[i] = (i % 2 == 0) ? u.card : u.accent;
    }

    auto waves = parseHexListVec4(currentPack.getMeta(p + "background_waves"));
    for (int i = 0; i < 3; ++i) {
      if (i < static_cast<int>(waves.size())) u.waves[i] = waves[i];
      else if (!waves.empty()) u.waves[i] = waves.back();
      else u.waves[i] = u.accent;
    }

    bool timedOut = false;
    shader.render(outPixels, width, height, u, &timedOut);
    if (timedOut) {
      if (++shaderTimeoutStreak >= 3) {
        shaderDisabled = true;
        appendError("Surface shader exceeded per-pixel instruction budget and was disabled.");
      }
      return false;
    }
    shaderTimeoutStreak = 0;
    return true;
  }

  bool renderOverlay(ID2D1Factory *factory, ID2D1RenderTarget *rt, IDWriteFactory *dwrite,
                     ID2D1SolidColorBrush *brush, const OverlayDrawContext &ctx,
                     int *outDrawCalls = nullptr) {
    if (outDrawCalls) *outDrawCalls = 0;
    if (!loaded) return false;
    bool drew = false;
    int totalCalls = 0;
    if (hasActiveThemeOverlay(ctx.layer)) {
      if (themeOverlay.draw(factory, rt, dwrite, brush, ctx)) {
        drew = true;
        totalCalls += themeOverlay.lastDrawCalls();
      } else if (!themeOverlay.error().empty()) {
        appendError(themeOverlay.error());
      }
    }
    if (hasActiveEffectOverlay(ctx.layer)) {
      if (effectOverlay.draw(factory, rt, dwrite, brush, ctx)) {
        drew = true;
        totalCalls += effectOverlay.lastDrawCalls();
      } else if (!effectOverlay.error().empty()) {
        appendError(effectOverlay.error());
      }
    }
    if (outDrawCalls) *outDrawCalls = totalCalls;
    return drew;
  }

  static bool validatePackBytes(const uint8_t *bytes, size_t len, std::string &errOut) {
    ThemePack pack = parseThemePack(bytes, len);
    if (!pack.valid) {
      errOut = "Invalid or corrupted theme pack.";
      return false;
    }
    ThemeRuntime rt;
    rt.loadPack(pack);
    if (!rt.error().empty()) {
      errOut = rt.error();
      return false;
    }
    if (pack.hasSurfaceShader()) {
      uint32_t probe[64]{};
      for (int i = 0; i < 3; ++i) {
        if (!rt.renderSurface(probe, 8, 8, 0.5f, false, 1.f)) {
          errOut = rt.error().empty() ? "Surface shader timed out during validation." : rt.error();
          return false;
        }
      }
    }
    if (pack.hasThemeOverlay()) {
      std::string err;
      if (!rt.themeOverlay.validateDryRun(err)) {
        errOut = err;
        return false;
      }
    }
    if (pack.hasEffectOverlay()) {
      std::string err;
      if (!rt.effectOverlay.validateDryRun(err)) {
        errOut = err;
        return false;
      }
    }
    return true;
  }

private:
  void appendError(const std::string &msg) {
    if (msg.empty()) return;
    if (lastError.empty()) lastError = msg;
    else if (lastError.find(msg) == std::string::npos) lastError += "\n" + msg;
  }

  bool loaded = false;
  uint64_t loadedStamp = 0;
  ThemePack currentPack;
  ShaderProgram shader;
  std::map<std::string, float> shaderOpts;
  bool shaderDisabled = false;
  bool themeSuppressed = false;
  bool effectSuppressed = false;
  bool hasEffectSchedule = false;
  int schedFromM = 0, schedFromD = 0, schedToM = 0, schedToD = 0;
  int shaderTimeoutStreak = 0;
  LuaOverlayScript themeOverlay;
  LuaOverlayScript effectOverlay;
  std::string lastError;
};

} // namespace finputTheme
