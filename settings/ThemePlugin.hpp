#pragma once
#include "SeasonalEffect.hpp"
#include "Theme.hpp"
#include "ThemeLua.hpp"
#include "theme/shader.hpp"
#include "settings.hpp"
#include <QColor>
#include <QImage>
#include <QMargins>
#include <QPainter>
#include <QRectF>
#include <QString>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace finput::ui {

struct ThemeChrome {
  double cornerRadius = 14.0;
  double borderThickness = 1.0;
  double panelBorderThickness = 1.0;
  double frostedPanelAlpha = 0.0;
  std::string prompt;
  std::string lightShadow; // "" | "offset" | "glow"
  std::string darkShadow;
  bool accentSelection = false;
};

struct ThemeOptionChoice {
  std::string value;
  std::map<std::string, std::string> label;
};

struct ThemeOptionDef {
  std::string key;
  std::string type;    // "bool" | "select" | "range"
  std::string binding; // "" | "variant" | "shader"
  std::string defaultValue;
  double min = 0.0;
  double max = 1.0;
  double step = 0.1;
  std::string doubleClick; // "" | "left" | "right"
  bool windowScope = false;
  std::map<std::string, std::string> label;
  std::vector<ThemeOptionChoice> choices;

  QString localizedLabel(bool ja) const;
  std::string nextValue(const std::string &current) const;
};

struct ThemeVariantDef {
  std::string key;
  std::map<std::string, std::string> label;
  std::map<std::string, std::string> darkPalette;
  std::map<std::string, std::string> lightPalette;
};

struct ThemeShaderDef {
  std::string key;
  std::string file;
  std::map<std::string, std::string> label;
};

struct ThemePlugin {
  int apiVersion = 1;
  std::string id;
  std::string kind = "theme"; // "theme" | "effect" | "bundle"
  std::string version = "1.0.0";
  std::string author;
  int order = 1000;
  std::filesystem::path directory;
  std::map<std::string, std::string> names;
  std::map<std::string, std::string> descriptions;
  std::vector<std::string> swatchLight;
  std::vector<std::string> swatchDark;
  std::string scheduleFrom;
  std::string scheduleTo;
  ThemeChrome chrome;
  std::map<std::string, std::string> darkPalette;
  std::map<std::string, std::string> lightPalette;
  std::vector<ThemeVariantDef> variants;
  std::string surfaceShaderFile;
  std::vector<ThemeShaderDef> shaders;
  int surfaceFps = 30;
  std::string overlayScriptFile;
  std::vector<std::string> overlayLayers;
  int overlayFps = 30;
  double overhangHeight = 0.0;
  std::string overlayEnabledBy;
  std::vector<std::string> platforms;
  std::vector<ThemeOptionDef> options;
  std::vector<std::string> assetFiles;

  bool isTheme() const { return kind == "theme" || kind == "bundle"; }
  bool isEffect() const { return kind == "effect" || kind == "bundle"; }
  bool isSupportedOnCurrentPlatform() const;
  QString localizedName(bool ja) const;
  QString localizedDescription(bool ja) const;
  std::vector<QColor> swatchColors(bool dark) const;
  QColor swatchColor(bool dark) const;

  const ThemeOptionDef *gestureOption(bool right) const;
  std::string optionValue(const std::string &key,
                          const std::map<std::string, std::string> *saved) const;
  int boundSelection(const std::string &binding,
                     const std::map<std::string, std::string> *saved) const;
  std::map<std::string, std::string>
  resolvedRawPalette(bool dark,
                     const std::map<std::string, std::string> *saved) const;
  Palette resolvePalette(bool dark,
                         const std::map<std::string, std::string> *saved) const;
  std::string
  resolveShaderFile(const std::map<std::string, std::string> *saved) const;
  bool overlayEnabled(const std::map<std::string, std::string> *saved) const;
};

struct ThemeValidationResult {
  bool valid = false;
  std::string error;
  std::optional<ThemePlugin> plugin;
};

bool isOmarchyLinux();
bool isPlatformSupported(const std::vector<std::string> &platforms,
                         bool onOmarchy);

ThemeValidationResult
loadThemePluginFromDir(const std::filesystem::path &dir,
                       bool validateScripts = true);

std::vector<ThemePlugin> loadUserThemes(const std::filesystem::path &themesDir);
const ThemePlugin *findThemePlugin(const std::vector<ThemePlugin> &plugins,
                                   const std::string &id, bool wantTheme);
uint64_t themesDirStamp(const std::filesystem::path &themesDir);

bool installThemePackage(const std::filesystem::path &packageOrDir,
                         const std::filesystem::path &themesDir,
                         std::string *installedId = nullptr,
                         std::string *error = nullptr);
bool exportThemePackage(const ThemePlugin &plugin,
                        const std::filesystem::path &outZipPath,
                        std::string *error = nullptr);
bool uninstallThemePlugin(const std::string &pluginId,
                          const std::filesystem::path &themesDir,
                          std::string *error = nullptr);

class ThemeRuntime {
  std::filesystem::path cachedThemesDir;
  uint64_t cachedDirStamp = 0;
  std::vector<ThemePlugin> catalog;

  std::string activeKey;
  bool activeDark = false;
  bool reduced = false;
  Palette resolvedPal;
  std::optional<ThemePlugin> activeTheme;
  std::optional<ThemePlugin> activeEffectPlugin;
  SeasonalEffect builtInEffect = SeasonalEffect::None;

  std::unique_ptr<finputTheme::ShaderProgram> shader;
  std::vector<uint32_t> shaderPixels;
  QImage shaderImage;
  double lastSurfaceTime = -1.0;

  std::unique_ptr<finputTheme::LuaOverlayScript> themeOverlay;
  std::unique_ptr<finputTheme::LuaOverlayScript> effectOverlay;

  std::map<std::string, std::string> activeThemeOpts;
  std::map<std::string, std::string> activeEffectOpts;

  void rebuildRuntime(const Settings &settings, bool dark);

public:
  ThemeRuntime() = default;

  void sync(const Settings &settings, const std::filesystem::path &themesDir,
            bool dark, std::optional<uint64_t> knownStamp = {});

  const std::vector<ThemePlugin> &plugins() const { return catalog; }
  const Palette &palette() const { return resolvedPal; }
  const ThemePlugin *themePlugin() const {
    return activeTheme ? &*activeTheme : nullptr;
  }
  const ThemePlugin *effectPlugin() const {
    return activeEffectPlugin ? &*activeEffectPlugin : nullptr;
  }
  SeasonalEffect seasonalEffect() const { return builtInEffect; }
  ThemeChrome chrome() const {
    return activeTheme ? activeTheme->chrome : ThemeChrome{};
  }

  bool hasSurfaceShader() const { return shader && shader->valid(); }
  bool hasLuaOverlay(const std::string &layer = {}) const {
    auto active = [&](const std::unique_ptr<finputTheme::LuaOverlayScript> &s) {
      if (!s || !s->isLoaded())
        return false;
      return layer.empty() ? true : s->isActiveForLayer(layer);
    };
    return active(themeOverlay) || active(effectOverlay);
  }
  bool hasAnyOverlay() const {
    return hasLuaOverlay() || builtInEffect != SeasonalEffect::None;
  }
  bool hasWindowEffect() const;
  double overhangHeight() const;
  bool hasShadow(bool dark) const;
  QMargins outerMargins(bool dark) const;
  bool resourcesChanged(const std::filesystem::path &dir) const {
    return dir != cachedThemesDir || themesDirStamp(dir) != cachedDirStamp;
  }
  bool wantsAnimation() const { return !reduced && (hasSurfaceShader() || hasAnyOverlay()); }
  int animationIntervalMs() const;
  int windowAnimationIntervalMs() const;

  bool handlesDoubleClick(bool right) const {
    return (activeTheme && activeTheme->gestureOption(right)) ||
           (activeEffectPlugin && activeEffectPlugin->gestureOption(right));
  }
  bool applyDoubleClick(bool right, Settings &settings) const;

  bool renderSurface(QPainter &p, const QRectF &cardRect, qreal cornerRadius,
                     bool dark, double timeSec);
  void renderOverlay(QPainter &p, const QRectF &layerRect,
                     const QRectF &cardRectInLayer, qreal cornerRadius,
                     const std::string &layer, bool dark, bool japaneseUi,
                     double timeSec, bool clipToCard = true,
                     float voiceRms = 0.0f);
};

QString pickLocalized(const std::map<std::string, std::string> &m, bool ja,
                      const QString &fallback);

} // namespace finput::ui
