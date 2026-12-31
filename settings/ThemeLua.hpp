#pragma once
#include <QImage>
#include <QPainter>
#include <QString>
#include <map>
#include <set>
#include <string>
#include <vector>

struct lua_State;
struct lua_Debug;

namespace finputTheme {

struct OverlayDrawContext {
  float width = 0.f;
  float height = 0.f;
  float scale = 1.f;
  float time = 0.f;
  float alpha = 1.f;
  bool dark = false;
  std::string layer;
  std::string lang = "zh";
  float cardX = 0.f;
  float cardY = 0.f;
  float cardWidth = 0.f;
  float cardHeight = 0.f;
  float cornerRadius = 14.f;
  float typingPulse = 0.f;
  float selectionPulse = 0.f;
  float voiceRms = 0.f;
};

class LuaOverlayScript {
  lua_State *L = nullptr;
  size_t memUsed = 0;
  size_t memLimit = 4 * 1024 * 1024;
  bool loaded = false;
  bool disabled = false;
  int drawCalls = 0;
  int maxDrawCalls = 512;
  int clipDepth = 0;
  int saveDepth = 0;
  std::string errMsg;
  std::set<std::string> layers;
  std::map<std::string, std::string> darkColors, lightColors, options;
  std::map<std::string, QImage> images;
  int darkColorsRef = -2;
  int lightColorsRef = -2;
  int optionsRef = -2;
  int ctxRef = -2;

  QPainter *activePainter = nullptr;
  QTransform baseTransform;
  OverlayDrawContext activeCtx;

  static void *sandboxAlloc(void *ud, void *ptr, size_t osize, size_t nsize);
  static void abortHook(lua_State *L, lua_Debug *ar);
  static LuaOverlayScript *getHost(lua_State *L);
  bool canDraw();
  QBrush resolveBrush(lua_State *L, int idx, float opacity, bool &ok) const;
  QColor parseColor(lua_State *L, int idx, bool &ok) const;
  void registerMetatables();
  void registerCanvasModule();
  void initCachedTables();
  void pushDrawContext();

public:
  LuaOverlayScript() = default;
  ~LuaOverlayScript();
  LuaOverlayScript(const LuaOverlayScript &) = delete;
  LuaOverlayScript &operator=(const LuaOverlayScript &) = delete;

  void close();
  bool load(const std::string &script,
            const std::vector<std::string> &allowedLayers,
            const std::map<std::string, std::string> &darkPalette,
            const std::map<std::string, std::string> &lightPalette,
            const std::map<std::string, std::string> &opts,
            const std::map<std::string, std::vector<uint8_t>> &pngAssets);

  bool isLoaded() const { return loaded && !disabled; }
  bool isActiveForLayer(const std::string &layer) const {
    return isLoaded() && layers.count(layer) > 0;
  }
  const std::string &error() const { return errMsg; }
  int lastDrawCalls() const { return drawCalls; }

  bool draw(QPainter &painter, const OverlayDrawContext &ctx);
  bool validateDryRun(const std::string &layer = "foreground");
};

} // namespace finputTheme
