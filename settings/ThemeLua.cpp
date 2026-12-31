#include "ThemeLua.hpp"
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QLinearGradient>
#include <QPainterPath>
#include <QPen>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

namespace finputTheme {
namespace {

constexpr const char *kPathMT = "finput.Path";
constexpr const char *kGradMT = "finput.Grad";
constexpr const char *kCtxMT = "finput.Ctx";
constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

struct LuaPathDef {
  QPainterPath path;
};

struct LuaGradStop {
  qreal pos = 0.0;
  QColor color;
};

struct LuaGradientDef {
  bool radial = false;
  qreal x0 = 0, y0 = 0, x1 = 0, y1 = 0; // radial: cx, cy, rx, ry
  std::vector<LuaGradStop> stops;
};

QColor colorFromHexInt(lua_Integer v, double alpha = 1.0) {
  uint32_t u = static_cast<uint32_t>(v);
  QColor c((u >> 16) & 255, (u >> 8) & 255, u & 255);
  c.setAlphaF(std::clamp(alpha, 0.0, 1.0));
  return c;
}

bool parseHexString(const char *s, QColor &out) {
  if (!s || s[0] != '#')
    return false;
  size_t len = std::strlen(s);
  if (len != 7 && len != 9)
    return false;
  uint32_t val = 0;
  for (size_t i = 1; i < len; ++i) {
    char ch = s[i];
    int d = (ch >= '0' && ch <= '9')   ? (ch - '0')
            : (ch >= 'a' && ch <= 'f') ? (ch - 'a' + 10)
            : (ch >= 'A' && ch <= 'F') ? (ch - 'A' + 10)
                                       : -1;
    if (d < 0)
      return false;
    val = (val << 4) | uint32_t(d);
  }
  if (len == 7) {
    out = QColor((val >> 16) & 255, (val >> 8) & 255, val & 255);
  } else {
    out = QColor((val >> 16) & 255, (val >> 8) & 255, val & 255,
                 (val >> 24) & 255);
  }
  return true;
}

double hash01(double x) {
  int32_t i = static_cast<int32_t>(std::floor(x));
  uint32_t u = static_cast<uint32_t>(i);
  u ^= u >> 16;
  u *= 0x7feb352du;
  u ^= u >> 15;
  u *= 0x846ca68bu;
  u ^= u >> 16;
  return static_cast<double>(u & 0x00ffffffu) / 16777216.0;
}

int l_path_gc(lua_State *L) {
  auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
  p->~LuaPathDef();
  return 0;
}

int l_path_new(lua_State *L) {
  void *mem = lua_newuserdatauv(L, sizeof(LuaPathDef), 0);
  new (mem) LuaPathDef();
  luaL_setmetatable(L, kPathMT);
  return 1;
}

int l_path_moveTo(lua_State *L) {
  auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
  p->path.moveTo(luaL_checknumber(L, 2), luaL_checknumber(L, 3));
  lua_pushvalue(L, 1);
  return 1;
}

int l_path_lineTo(lua_State *L) {
  auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
  p->path.lineTo(luaL_checknumber(L, 2), luaL_checknumber(L, 3));
  lua_pushvalue(L, 1);
  return 1;
}

int l_path_cubicTo(lua_State *L) {
  auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
  p->path.cubicTo(luaL_checknumber(L, 2), luaL_checknumber(L, 3),
                  luaL_checknumber(L, 4), luaL_checknumber(L, 5),
                  luaL_checknumber(L, 6), luaL_checknumber(L, 7));
  lua_pushvalue(L, 1);
  return 1;
}

int l_path_quadTo(lua_State *L) {
  auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
  p->path.quadTo(luaL_checknumber(L, 2), luaL_checknumber(L, 3),
                 luaL_checknumber(L, 4), luaL_checknumber(L, 5));
  lua_pushvalue(L, 1);
  return 1;
}

int l_path_close(lua_State *L) {
  auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 1, kPathMT));
  p->path.closeSubpath();
  lua_pushvalue(L, 1);
  return 1;
}

int l_grad_gc(lua_State *L) {
  auto *g = static_cast<LuaGradientDef *>(luaL_checkudata(L, 1, kGradMT));
  g->~LuaGradientDef();
  return 0;
}

bool readStops(lua_State *L, int tblIdx, std::vector<LuaGradStop> &out) {
  if (!lua_istable(L, tblIdx))
    return false;
  lua_Integer n = luaL_len(L, tblIdx);
  if (n < 1 || n > 32)
    return false;
  out.reserve(size_t(n));
  for (lua_Integer i = 1; i <= n; ++i) {
    lua_rawgeti(L, tblIdx, i);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      return false;
    }
    lua_rawgeti(L, -1, 1);
    double pos = std::clamp(lua_tonumber(L, -1), 0.0, 1.0);
    lua_pop(L, 1);

    lua_rawgeti(L, -1, 2);
    QColor col;
    bool ok = false;
    if (lua_isinteger(L, -1) || lua_isnumber(L, -1)) {
      col = colorFromHexInt(lua_tointeger(L, -1));
      ok = true;
    } else if (lua_isstring(L, -1)) {
      ok = parseHexString(lua_tostring(L, -1), col);
    }
    lua_pop(L, 1);

    lua_rawgeti(L, -1, 3);
    if (lua_isnumber(L, -1))
      col.setAlphaF(std::clamp(lua_tonumber(L, -1), 0.0, 1.0));
    lua_pop(L, 2);

    if (!ok)
      return false;
    out.push_back({pos, col});
  }
  return !out.empty();
}

int makeGradient(lua_State *L, int base, bool radial) {
  qreal a = luaL_checknumber(L, base);
  qreal b = luaL_checknumber(L, base + 1);
  qreal c = luaL_checknumber(L, base + 2);
  qreal d = luaL_checknumber(L, base + 3);
  std::vector<LuaGradStop> stops;
  if (!readStops(L, base + 4, stops))
    return luaL_error(L, "invalid gradient stops");
  void *mem = lua_newuserdatauv(L, sizeof(LuaGradientDef), 0);
  auto *g = new (mem) LuaGradientDef();
  g->radial = radial;
  g->x0 = a;
  g->y0 = b;
  g->x1 = c;
  g->y1 = d;
  g->stops = std::move(stops);
  luaL_setmetatable(L, kGradMT);
  return 1;
}

int l_canvas_linear(lua_State *L) { return makeGradient(L, 1, false); }
int l_canvas_radial(lua_State *L) { return makeGradient(L, 1, true); }
int l_ctx_linear(lua_State *L) { return makeGradient(L, 2, false); }
int l_ctx_radial(lua_State *L) { return makeGradient(L, 2, true); }

int l_hash(lua_State *L) {
  lua_pushnumber(L, hash01(luaL_checknumber(L, 1)));
  return 1;
}

int l_smoothstep(lua_State *L) {
  double e0 = luaL_checknumber(L, 1), e1 = luaL_checknumber(L, 2),
         x = luaL_checknumber(L, 3);
  double t = (e0 == e1) ? (x < e0 ? 0.0 : 1.0)
                        : std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
  lua_pushnumber(L, t * t * (3.0 - 2.0 * t));
  return 1;
}

int l_clamp(lua_State *L) {
  double x = luaL_checknumber(L, 1), lo = luaL_checknumber(L, 2),
         hi = luaL_checknumber(L, 3);
  lua_pushnumber(L, std::clamp(x, lo, hi));
  return 1;
}

int l_mix(lua_State *L) {
  double a = luaL_checknumber(L, 1), b = luaL_checknumber(L, 2),
         t = luaL_checknumber(L, 3);
  lua_pushnumber(L, a + (b - a) * t);
  return 1;
}

} // namespace

LuaOverlayScript::~LuaOverlayScript() { close(); }

void *LuaOverlayScript::sandboxAlloc(void *ud, void *ptr, size_t osize,
                                     size_t nsize) {
  auto *self = static_cast<LuaOverlayScript *>(ud);
  size_t oldSz = ptr ? osize : 0;
  if (nsize == 0) {
    if (ptr) {
      if (self->memUsed >= oldSz)
        self->memUsed -= oldSz;
      else
        self->memUsed = 0;
      std::free(ptr);
    }
    return nullptr;
  }
  if (nsize > oldSz && self->memUsed + (nsize - oldSz) > self->memLimit)
    return nullptr;
  void *np = std::realloc(ptr, nsize);
  if (!np)
    return nullptr;
  if (nsize >= oldSz)
    self->memUsed += (nsize - oldSz);
  else if (self->memUsed >= (oldSz - nsize))
    self->memUsed -= (oldSz - nsize);
  else
    self->memUsed = 0;
  return np;
}

void LuaOverlayScript::abortHook(lua_State *L, lua_Debug *) {
  luaL_error(L, "overlay script instruction budget exceeded");
}

LuaOverlayScript *LuaOverlayScript::getHost(lua_State *L) {
  lua_getfield(L, LUA_REGISTRYINDEX, "finput_host");
  auto *h = static_cast<LuaOverlayScript *>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return h;
}

bool LuaOverlayScript::canDraw() {
  if (!activePainter || disabled)
    return false;
  if (drawCalls >= maxDrawCalls)
    return false;
  ++drawCalls;
  return true;
}

QColor LuaOverlayScript::parseColor(lua_State *L, int idx, bool &ok) const {
  ok = false;
  if (lua_isinteger(L, idx) || lua_isnumber(L, idx)) {
    ok = true;
    return colorFromHexInt(lua_tointeger(L, idx));
  }
  if (lua_isstring(L, idx)) {
    QColor c;
    if (parseHexString(lua_tostring(L, idx), c)) {
      ok = true;
      return c;
    }
  }
  return {};
}

QBrush LuaOverlayScript::resolveBrush(lua_State *L, int idx, float opacity,
                                      bool &ok) const {
  ok = false;
  double a = std::clamp(double(opacity) * double(activeCtx.alpha), 0.0, 1.0);
  if (a <= 0.001)
    return {};
  if (auto *g = static_cast<LuaGradientDef *>(luaL_testudata(L, idx, kGradMT))) {
    ok = true;
    if (!g->radial) {
      QLinearGradient lg(g->x0, g->y0, g->x1, g->y1);
      for (const auto &st : g->stops) {
        QColor c = st.color;
        c.setAlphaF(c.alphaF() * a);
        lg.setColorAt(st.pos, c);
      }
      return QBrush(lg);
    }
    qreal r = std::max(std::abs(g->x1), std::abs(g->y1));
    if (r < 1e-4)
      r = 1.0;
    QRadialGradient rg(g->x0, g->y0, r);
    for (const auto &st : g->stops) {
      QColor c = st.color;
      c.setAlphaF(c.alphaF() * a);
      rg.setColorAt(st.pos, c);
    }
    QBrush br(rg);
    if (std::abs(g->x1 - g->y1) > 1e-4 && g->x1 > 1e-4 && g->y1 > 1e-4) {
      QTransform tr;
      tr.translate(g->x0, g->y0);
      tr.scale(g->x1 / r, g->y1 / r);
      tr.translate(-g->x0, -g->y0);
      br.setTransform(tr);
    }
    return br;
  }
  QColor c = parseColor(L, idx, ok);
  if (!ok)
    return {};
  c.setAlphaF(c.alphaF() * a);
  return QBrush(c);
}

void LuaOverlayScript::close() {
  if (L) {
    lua_close(L);
    L = nullptr;
  }
  memUsed = 0;
  loaded = false;
  disabled = false;
  darkColorsRef = lightColorsRef = optionsRef = ctxRef = LUA_NOREF;
  layers.clear();
  images.clear();
  darkColors.clear();
  lightColors.clear();
  options.clear();
}

void LuaOverlayScript::registerMetatables() {
  lua_pushlightuserdata(L, this);
  lua_setfield(L, LUA_REGISTRYINDEX, "finput_host");

  luaL_newmetatable(L, kPathMT);
  lua_pushcfunction(L, l_path_gc);
  lua_setfield(L, -2, "__gc");
  lua_newtable(L);
  lua_pushcfunction(L, l_path_moveTo);
  lua_setfield(L, -2, "moveTo");
  lua_pushcfunction(L, l_path_lineTo);
  lua_setfield(L, -2, "lineTo");
  lua_pushcfunction(L, l_path_cubicTo);
  lua_setfield(L, -2, "cubicTo");
  lua_pushcfunction(L, l_path_quadTo);
  lua_setfield(L, -2, "quadTo");
  lua_pushcfunction(L, l_path_close);
  lua_setfield(L, -2, "close");
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);

  luaL_newmetatable(L, kGradMT);
  lua_pushcfunction(L, l_grad_gc);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  auto ctxSave = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter && s->saveDepth < 32) {
      s->activePainter->save();
      ++s->saveDepth;
    }
    return 0;
  };
  auto ctxRestore = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter && s->saveDepth > 0) {
      s->activePainter->restore();
      --s->saveDepth;
    }
    return 0;
  };
  auto ctxTranslate = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter)
      s->activePainter->translate(luaL_checknumber(L, 2),
                                  luaL_checknumber(L, 3));
    return 0;
  };
  auto ctxRotate = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter)
      s->activePainter->rotate(luaL_checknumber(L, 2) * kRadToDeg);
    return 0;
  };
  auto ctxScale = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter) {
      qreal sx = luaL_checknumber(L, 2);
      qreal sy = luaL_optnumber(L, 3, sx);
      s->activePainter->scale(sx, sy);
    }
    return 0;
  };
  auto ctxSetMatrix = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter) {
      qreal tx = luaL_checknumber(L, 2), ty = luaL_checknumber(L, 3);
      qreal rad = luaL_optnumber(L, 4, 0.0);
      qreal sx = luaL_optnumber(L, 5, 1.0), sy = luaL_optnumber(L, 6, sx);
      QTransform tr;
      tr.translate(tx, ty);
      tr.rotate(rad * kRadToDeg);
      tr.scale(sx, sy);
      s->activePainter->setTransform(tr * s->baseTransform);
    }
    return 0;
  };
  auto ctxResetTransform = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter)
      s->activePainter->setTransform(s->baseTransform);
    return 0;
  };
  auto ctxClipRect = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter && s->clipDepth < 16) {
      s->activePainter->save();
      s->activePainter->setClipRect(QRectF(luaL_checknumber(L, 2),
                                           luaL_checknumber(L, 3),
                                           luaL_checknumber(L, 4),
                                           luaL_checknumber(L, 5)),
                                    Qt::IntersectClip);
      ++s->clipDepth;
    }
    return 0;
  };
  auto ctxPopClip = [](lua_State *L) -> int {
    if (auto *s = getHost(L); s && s->activePainter && s->clipDepth > 0) {
      s->activePainter->restore();
      --s->clipDepth;
    }
    return 0;
  };
  auto ctxFillRect = [](lua_State *L) -> int {
    auto *s = getHost(L);
    if (!s || !s->canDraw())
      return 0;
    bool ok = false;
    QBrush br = s->resolveBrush(L, 6, float(luaL_optnumber(L, 7, 1.0)), ok);
    if (ok) {
      s->activePainter->setPen(Qt::NoPen);
      s->activePainter->setBrush(br);
      s->activePainter->drawRect(QRectF(luaL_checknumber(L, 2),
                                        luaL_checknumber(L, 3),
                                        luaL_checknumber(L, 4),
                                        luaL_checknumber(L, 5)));
    }
    return 0;
  };
  auto ctxFillRounded = [](lua_State *L) -> int {
    auto *s = getHost(L);
    if (!s || !s->canDraw())
      return 0;
    qreal r = luaL_checknumber(L, 6);
    bool ok = false;
    QBrush br = s->resolveBrush(L, 7, float(luaL_optnumber(L, 8, 1.0)), ok);
    if (ok) {
      s->activePainter->setPen(Qt::NoPen);
      s->activePainter->setBrush(br);
      s->activePainter->drawRoundedRect(QRectF(luaL_checknumber(L, 2),
                                               luaL_checknumber(L, 3),
                                               luaL_checknumber(L, 4),
                                               luaL_checknumber(L, 5)),
                                        r, r);
    }
    return 0;
  };
  auto ctxStrokeRounded = [](lua_State *L) -> int {
    auto *s = getHost(L);
    if (!s || !s->canDraw())
      return 0;
    qreal r = luaL_checknumber(L, 6);
    qreal sw = luaL_optnumber(L, 8, 1.0);
    bool ok = false;
    QBrush br = s->resolveBrush(L, 7, float(luaL_optnumber(L, 9, 1.0)), ok);
    if (ok) {
      s->activePainter->setBrush(Qt::NoBrush);
      s->activePainter->setPen(QPen(br, sw));
      s->activePainter->drawRoundedRect(QRectF(luaL_checknumber(L, 2),
                                               luaL_checknumber(L, 3),
                                               luaL_checknumber(L, 4),
                                               luaL_checknumber(L, 5)),
                                        r, r);
    }
    return 0;
  };
  auto ctxFillEllipse = [](lua_State *L) -> int {
    auto *s = getHost(L);
    if (!s || !s->canDraw())
      return 0;
    bool ok = false;
    QBrush br = s->resolveBrush(L, 6, float(luaL_optnumber(L, 7, 1.0)), ok);
    if (ok) {
      s->activePainter->setPen(Qt::NoPen);
      s->activePainter->setBrush(br);
      s->activePainter->drawEllipse(
          QPointF(luaL_checknumber(L, 2), luaL_checknumber(L, 3)),
          luaL_checknumber(L, 4), luaL_checknumber(L, 5));
    }
    return 0;
  };
  auto ctxStrokeEllipse = [](lua_State *L) -> int {
    auto *s = getHost(L);
    if (!s || !s->canDraw())
      return 0;
    qreal sw = luaL_optnumber(L, 7, 1.0);
    bool ok = false;
    QBrush br = s->resolveBrush(L, 6, float(luaL_optnumber(L, 8, 1.0)), ok);
    if (ok) {
      s->activePainter->setBrush(Qt::NoBrush);
      s->activePainter->setPen(QPen(br, sw));
      s->activePainter->drawEllipse(
          QPointF(luaL_checknumber(L, 2), luaL_checknumber(L, 3)),
          luaL_checknumber(L, 4), luaL_checknumber(L, 5));
    }
    return 0;
  };
  auto ctxDrawLine = [](lua_State *L) -> int {
    auto *s = getHost(L);
    if (!s || !s->canDraw())
      return 0;
    qreal sw = luaL_optnumber(L, 7, 1.0);
    bool ok = false;
    QBrush br = s->resolveBrush(L, 6, float(luaL_optnumber(L, 8, 1.0)), ok);
    if (ok) {
      s->activePainter->setPen(
          QPen(br, sw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      s->activePainter->drawLine(
          QPointF(luaL_checknumber(L, 2), luaL_checknumber(L, 3)),
          QPointF(luaL_checknumber(L, 4), luaL_checknumber(L, 5)));
    }
    return 0;
  };
  auto ctxFillPath = [](lua_State *L) -> int {
    auto *s = getHost(L);
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 2, kPathMT));
    if (!s || !s->canDraw())
      return 0;
    bool ok = false;
    QBrush br = s->resolveBrush(L, 3, float(luaL_optnumber(L, 4, 1.0)), ok);
    if (ok) {
      s->activePainter->setPen(Qt::NoPen);
      s->activePainter->setBrush(br);
      s->activePainter->drawPath(p->path);
    }
    return 0;
  };
  auto ctxStrokePath = [](lua_State *L) -> int {
    auto *s = getHost(L);
    auto *p = static_cast<LuaPathDef *>(luaL_checkudata(L, 2, kPathMT));
    if (!s || !s->canDraw())
      return 0;
    qreal sw = luaL_optnumber(L, 4, 1.0);
    bool ok = false;
    QBrush br = s->resolveBrush(L, 3, float(luaL_optnumber(L, 5, 1.0)), ok);
    if (ok) {
      s->activePainter->setBrush(Qt::NoBrush);
      s->activePainter->setPen(
          QPen(br, sw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      s->activePainter->drawPath(p->path);
    }
    return 0;
  };
  auto ctxDrawText = [](lua_State *L) -> int {
    auto *s = getHost(L);
    size_t len = 0;
    const char *utf8 = luaL_checklstring(L, 2, &len);
    if (!s || !s->canDraw() || !utf8 || len == 0 || len > 128)
      return 0;
    qreal x = luaL_checknumber(L, 3), y = luaL_checknumber(L, 4);
    qreal sz = std::clamp(luaL_checknumber(L, 5), 6.0, 96.0);
    bool ok = false;
    QBrush br = s->resolveBrush(L, 6, float(luaL_optnumber(L, 7, 1.0)), ok);
    bool mono = lua_toboolean(L, 8) != 0;
    if (ok) {
      QFont f(mono ? QStringLiteral("monospace") : QStringLiteral("Noto Sans CJK SC"));
      f.setPixelSize(int(std::lround(sz)));
      s->activePainter->setFont(f);
      s->activePainter->setPen(QPen(br, 1.0));
      s->activePainter->drawText(
          QRectF(x, y, sz * double(len) * 2.0 + 48.0, sz * 1.8),
          Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine,
          QString::fromUtf8(utf8, int(len)));
    }
    return 0;
  };
  auto ctxDrawImage = [](lua_State *L) -> int {
    auto *s = getHost(L);
    const char *name = luaL_checkstring(L, 2);
    if (!s || !s->canDraw() || !name)
      return 0;
    auto it = s->images.find(name);
    if (it == s->images.end() || it->second.isNull())
      return 0;
    qreal a = std::clamp(luaL_optnumber(L, 7, 1.0) * double(s->activeCtx.alpha),
                         0.0, 1.0);
    if (a > 0.001) {
      qreal prev = s->activePainter->opacity();
      s->activePainter->setOpacity(prev * a);
      s->activePainter->drawImage(QRectF(luaL_checknumber(L, 3),
                                         luaL_checknumber(L, 4),
                                         luaL_checknumber(L, 5),
                                         luaL_checknumber(L, 6)),
                                  it->second);
      s->activePainter->setOpacity(prev);
    }
    return 0;
  };

  luaL_newmetatable(L, kCtxMT);
  lua_newtable(L);
  const luaL_Reg funcs[] = {
      {"linearGradient", l_ctx_linear},
      {"radialGradient", l_ctx_radial},
      {"save", ctxSave},
      {"restore", ctxRestore},
      {"translate", ctxTranslate},
      {"rotate", ctxRotate},
      {"scale", ctxScale},
      {"setMatrix", ctxSetMatrix},
      {"resetTransform", ctxResetTransform},
      {"clipRect", ctxClipRect},
      {"popClip", ctxPopClip},
      {"fillRect", ctxFillRect},
      {"fillRoundedRect", ctxFillRounded},
      {"strokeRoundedRect", ctxStrokeRounded},
      {"fillEllipse", ctxFillEllipse},
      {"strokeEllipse", ctxStrokeEllipse},
      {"drawLine", ctxDrawLine},
      {"fillPath", ctxFillPath},
      {"strokePath", ctxStrokePath},
      {"drawText", ctxDrawText},
      {"drawImage", ctxDrawImage},
      {nullptr, nullptr},
  };
  luaL_setfuncs(L, funcs, 0);
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);
}

void LuaOverlayScript::registerCanvasModule() {
  lua_newtable(L);
  lua_pushcfunction(L, l_path_new);
  lua_setfield(L, -2, "path");
  lua_pushcfunction(L, l_canvas_linear);
  lua_setfield(L, -2, "linearGradient");
  lua_pushcfunction(L, l_canvas_radial);
  lua_setfield(L, -2, "radialGradient");
  lua_pushcfunction(L, l_hash);
  lua_setfield(L, -2, "hash");
  lua_pushcfunction(L, l_smoothstep);
  lua_setfield(L, -2, "smoothstep");
  lua_pushcfunction(L, l_clamp);
  lua_setfield(L, -2, "clamp");
  lua_pushcfunction(L, l_mix);
  lua_setfield(L, -2, "mix");
  lua_setglobal(L, "canvas");
}

void LuaOverlayScript::initCachedTables() {
  auto makeColorTbl = [&](const std::map<std::string, std::string> &m) {
    lua_createtable(L, 0, int(m.size()));
    for (const auto &[k, v] : m) {
      lua_pushlstring(L, v.data(), v.size());
      lua_setfield(L, -2, k.c_str());
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
  };
  darkColorsRef = makeColorTbl(darkColors);
  lightColorsRef = makeColorTbl(lightColors);

  lua_createtable(L, 0, int(options.size()));
  for (const auto &[k, v] : options) {
    if (v == "true" || v == "True") {
      lua_pushboolean(L, 1);
    } else if (v == "false" || v == "False") {
      lua_pushboolean(L, 0);
    } else {
      char *end = nullptr;
      double num = std::strtod(v.c_str(), &end);
      if (end && *end == '\0' && end != v.c_str() && std::isfinite(num))
        lua_pushnumber(L, num);
      else
        lua_pushlstring(L, v.data(), v.size());
    }
    lua_setfield(L, -2, k.c_str());
  }
  optionsRef = luaL_ref(L, LUA_REGISTRYINDEX);

  lua_createtable(L, 0, 20);
  luaL_setmetatable(L, kCtxMT);
  ctxRef = luaL_ref(L, LUA_REGISTRYINDEX);
}

void LuaOverlayScript::pushDrawContext() {
  if (ctxRef == LUA_NOREF)
    initCachedTables();
  lua_rawgeti(L, LUA_REGISTRYINDEX, ctxRef);
  lua_pushnumber(L, activeCtx.width); lua_setfield(L, -2, "width");
  lua_pushnumber(L, activeCtx.height); lua_setfield(L, -2, "height");
  lua_pushnumber(L, activeCtx.scale); lua_setfield(L, -2, "scale");
  lua_pushnumber(L, activeCtx.time); lua_setfield(L, -2, "time");
  lua_pushnumber(L, activeCtx.alpha); lua_setfield(L, -2, "alpha");
  lua_pushboolean(L, activeCtx.dark ? 1 : 0); lua_setfield(L, -2, "dark");
  lua_pushlstring(L, activeCtx.layer.data(), activeCtx.layer.size());
  lua_setfield(L, -2, "layer");
  lua_pushlstring(L, activeCtx.lang.data(), activeCtx.lang.size());
  lua_setfield(L, -2, "lang");
  lua_pushnumber(L, activeCtx.typingPulse); lua_setfield(L, -2, "typingPulse");
  lua_pushnumber(L, activeCtx.selectionPulse); lua_setfield(L, -2, "selectionPulse");
  lua_pushnumber(L, activeCtx.voiceRms); lua_setfield(L, -2, "voiceRms");
  float cw = activeCtx.cardWidth > 0.f ? activeCtx.cardWidth : activeCtx.width;
  float ch = activeCtx.cardHeight > 0.f ? activeCtx.cardHeight : activeCtx.height;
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

bool LuaOverlayScript::load(
    const std::string &script, const std::vector<std::string> &allowedLayers,
    const std::map<std::string, std::string> &darkPalette,
    const std::map<std::string, std::string> &lightPalette,
    const std::map<std::string, std::string> &opts,
    const std::map<std::string, std::vector<uint8_t>> &pngAssets) {
  close();
  errMsg.clear();
  if (script.empty())
    return false;

#if LUA_VERSION_NUM >= 505
  L = lua_newstate(sandboxAlloc, this, luaL_makeseed(nullptr));
#else
  L = lua_newstate(sandboxAlloc, this);
#endif
  if (!L) {
    errMsg = "Unable to allocate Lua sandbox state";
    return false;
  }

  // Open only safe standard libraries (no io, os, package, debug, dofile).
  luaL_requiref(L, "_G", luaopen_base, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1); lua_pop(L, 1);

  for (const char *unsafe :
       {"dofile", "loadfile", "load", "collectgarbage", "require", "rawequal",
        "rawget", "rawset", "rawlen", "getmetatable", "setmetatable"}) {
    lua_pushnil(L);
    lua_setglobal(L, unsafe);
  }

  darkColors = darkPalette;
  lightColors = lightPalette;
  options = opts;
  layers.insert(allowedLayers.begin(), allowedLayers.end());
  for (const auto &[name, bytes] : pngAssets) {
    QImage img;
    if (img.loadFromData(bytes.data(), int(bytes.size()), "PNG"))
      images.emplace(name, std::move(img));
  }

  registerMetatables();
  registerCanvasModule();

  lua_sethook(L, abortHook, LUA_MASKCOUNT, 200000);
  if (luaL_loadbufferx(L, script.data(), script.size(), "overlay.lua", "t") !=
          LUA_OK ||
      lua_pcall(L, 0, 0, 0) != LUA_OK) {
    errMsg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua load error";
    close();
    return false;
  }
  lua_sethook(L, nullptr, 0, 0);

  lua_getglobal(L, "on_draw");
  bool hasDraw = lua_isfunction(L, -1);
  lua_pop(L, 1);
  if (!hasDraw) {
    errMsg = "overlay.lua must define global function on_draw(ctx)";
    close();
    return false;
  }

  loaded = true;
  return true;
}

bool LuaOverlayScript::draw(QPainter &painter, const OverlayDrawContext &ctx) {
  if (!isActiveForLayer(ctx.layer))
    return false;

  activePainter = &painter;
  activeCtx = ctx;
  drawCalls = 0;
  clipDepth = 0;
  saveDepth = 0;

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing);
  baseTransform = painter.transform();

  lua_getglobal(L, "on_draw");
  pushDrawContext();
  lua_sethook(L, abortHook, LUA_MASKCOUNT, 200000);
  int rc = lua_pcall(L, 1, 0, 0);
  lua_sethook(L, nullptr, 0, 0);

  while (clipDepth > 0) {
    painter.restore();
    --clipDepth;
  }
  while (saveDepth > 0) {
    painter.restore();
    --saveDepth;
  }
  painter.restore();
  activePainter = nullptr;

  if (rc != LUA_OK) {
    errMsg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua draw error";
    lua_pop(L, 1);
    disabled = true;
    return false;
  }
  return true;
}

bool LuaOverlayScript::validateDryRun(const std::string &layer) {
  if (!isLoaded())
    return false;
  QImage scratch(64, 64, QImage::Format_ARGB32_Premultiplied);
  scratch.fill(Qt::transparent);
  QPainter p(&scratch);
  OverlayDrawContext ctx;
  ctx.layer = layer;
  ctx.width = 240.f;
  ctx.height = layer == "overhang" ? 32.f : (layer == "ambient" ? 70.f : 80.f);
  ctx.cardX = layer == "ambient" ? 12.f : 0.f;
  ctx.cardY = layer == "ambient" ? 18.f : 0.f;
  ctx.cardWidth = layer == "ambient" ? 216.f : ctx.width;
  ctx.cardHeight = layer == "ambient" ? 34.f : ctx.height;
  ctx.time = 0.5f;
  ctx.dark = true;
  return draw(p, ctx);
}

} // namespace finputTheme
