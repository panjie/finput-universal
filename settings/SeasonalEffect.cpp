#include "SeasonalEffect.hpp"
#include <QDate>
#include <QDateTime>
#include <QLinearGradient>
#include <QPainterPath>
#include <QPen>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace finput::ui {
namespace {

constexpr double kPi = 3.14159265358979323846;

double hash01(int seed) {
  uint32_t x = static_cast<uint32_t>(seed);
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return static_cast<double>(x & 0x00ffffffU) / 16777216.0;
}

double smoothstep(double edge0, double edge1, double x) {
  if (edge0 == edge1)
    return x < edge0 ? 0.0 : 1.0;
  double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

QColor rgbAlpha(uint32_t hex, double alpha) {
  QColor c((hex >> 16) & 255, (hex >> 8) & 255, hex & 255);
  c.setAlphaF(std::clamp(alpha, 0.0, 1.0));
  return c;
}

uint32_t mix32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

uint32_t localHourStamp() {
  auto now = QDateTime::currentDateTime();
  auto d = now.date();
  return static_cast<uint32_t>(d.year() * 1000000 + d.month() * 10000 +
                               d.day() * 100 + now.time().hour());
}

int hourlyEffectIndex(int seed, uint32_t hour, int count) {
  if (count <= 1)
    return 0;
  auto pick = [&](uint32_t h) {
    return static_cast<int>(mix32(static_cast<uint32_t>(seed) ^ (h * 0x9e3779b9u)) %
                            static_cast<uint32_t>(count));
  };
  int cur = pick(hour);
  if (hour > 0 && cur == pick(hour - 1))
    cur = (cur + 1) % count;
  return cur;
}

void drawSakura(QPainter &p, const QRectF &card, bool dark, double t) {
  const double ox = card.left(), oy = card.top();
  const double w = card.width(), h = card.height();
  if (w < 16 || h < 16)
    return;

  static const QPainterPath petal = [] {
    QPainterPath path;
    path.moveTo(-5.0, 1.6);
    path.cubicTo(-2.0, 1.0, -1.0, -4.6, 4.7, -2.4);
    path.lineTo(3.6, -1.1);
    path.lineTo(5.0, -0.9);
    path.cubicTo(4.5, 2.7, 0.5, 3.6, -5.0, 1.6);
    path.closeSubpath();
    return path;
  }();

  QLinearGradient grad(-5.0, 2.0, 5.0, -2.0);
  grad.setColorAt(0.0, rgbAlpha(0xD95086, 1.0));
  grad.setColorAt(0.38, rgbAlpha(0xFF95B6, 1.0));
  grad.setColorAt(0.78, rgbAlpha(dark ? 0xFFEBEF : 0xFFD4E3, 1.0));
  grad.setColorAt(1.0, rgbAlpha(0xF88FB0, 1.0));

  auto drawPetal = [&](double x, double y, double sz, double angleRad,
                       double fold, double opacity) {
    if (opacity <= 0.01)
      return;
    p.save();
    p.setOpacity(std::clamp(opacity, 0.0, 1.0));
    p.translate(ox + x, oy + y);
    p.rotate(angleRad * 180.0 / kPi);
    p.scale(sz, sz * fold);
    p.setPen(Qt::NoPen);
    p.setBrush(grad);
    p.drawPath(petal);
    if (sz > 0.65) {
      p.setPen(QPen(rgbAlpha(0xFFF6F9, 0.7), 0.55));
      p.drawLine(QPointF(-4.0, 1.5), QPointF(2.0, -0.4));
    }
    p.restore();
  };

  const bool large = (w >= 480.0 && h >= 300.0);
  int count = static_cast<int>(
      large ? std::clamp(w * h / 11000.0, 24.0, 46.0)
            : std::clamp(w * h / 1600.0, 10.0, 32.0));
  for (int i = 0; i < count; ++i) {
    double z = (i % 3) * 0.5;
    double phase = t * (0.10 + 0.05 * z) + (i + 0.5) / count;
    double frac = phase - std::floor(phase);
    double wind = t * 1.256637 + i * 2.4;
    double u = std::fmod(0.86 + i * 0.618034, 1.0);
    double x = w * (0.16 + 0.80 * u - 0.16 * frac) + 7.0 * std::sin(wind);
    double y = (h + 24.0) * frac - 12.0 + 1.8 * std::sin(wind * 2.0);
    double flutter = std::sin(wind * 1.5);
    double fade = std::min({1.0, frac * 9.0, (1.0 - frac) * 9.0});
    double light = 1.0 - 0.68 * smoothstep(0.22 * h, 0.43 * h, y) *
                             smoothstep(h, h - 8.0, y);
    drawPetal(x, y, 0.48 + 0.48 * z, wind * 0.5 + 0.65 * flutter,
              0.22 + 0.78 * std::abs(flutter), (0.5 + 0.48 * z) * fade * light);
  }

  drawPetal(12.0, h - 4.0, 0.95, -0.18, 0.95, 0.95);
  drawPetal(23.0, h - 2.5, 0.68, 0.52, 0.70, 0.82);
}

void drawFirefly(QPainter &p, const QRectF &card, bool dark, double t) {
  const double ox = card.left(), oy = card.top();
  const double w = card.width(), h = card.height();
  if (w < 12 || h < 12)
    return;

  const bool large = (w >= 480.0 && h >= 300.0);

  // Swaying grass tufts along bottom edge
  {
    int tufts = static_cast<int>(
        large ? std::clamp(w / 70.0, 6.0, 14.0)
              : std::clamp(w / 70.0, 3.0, 7.0));
    QPainterPath grass;
    for (int tuft = 0; tuft < tufts; ++tuft) {
      double tx = w * (0.07 + 0.86 * (tuft + 0.5) / tufts) +
                  (hash01(tuft * 37 + 5) - 0.5) * w * 0.06;
      for (int b = 0; b < 3; ++b) {
        int seed = tuft * 211 + b * 37 + 911;
        double bx = tx + (b - 1) * 2.2 + (hash01(seed) - 0.5) * 1.2;
        double bh = 5.0 + 5.5 * hash01(seed + 1);
        double lean =
            (b - 1) * 2.4 + (hash01(seed + 2) - 0.5) * 2.5 +
            1.1 * std::sin(t * (0.7 + 0.6 * hash01(seed + 3)) +
                           hash01(seed + 4) * 6.2831853);
        double half = 1.0 + 0.5 * hash01(seed + 5);
        grass.moveTo(bx - half, 0.0);
        grass.quadTo(bx - half * 0.4 + lean * 0.35, -bh * 0.55, bx + lean, -bh);
        grass.quadTo(bx + half * 0.4 + lean * 0.35, -bh * 0.55, bx + half, 0.0);
        grass.closeSubpath();
      }
    }
    QLinearGradient gg(0.0, 0.0, 0.0, -11.0);
    gg.setColorAt(0.0, rgbAlpha(dark ? 0x336B38 : 0x3D753D, dark ? 0.80 : 0.72));
    gg.setColorAt(1.0, rgbAlpha(dark ? 0x73BD5C : 0x6BA85C, dark ? 0.85 : 0.78));
    p.save();
    p.translate(ox, oy + h);
    p.setPen(Qt::NoPen);
    p.setBrush(gg);
    p.drawPath(grass);
    p.restore();
  }

  auto lightAt = [&](double y) {
    return 1.0 - 0.45 * smoothstep(0.22 * h, 0.43 * h, y) *
                     smoothstep(h, h - 8.0, y);
  };

  auto shine = [&](double x, double y, double radius, double core,
                   double opacity, int tint) {
    if (opacity <= 0.01 || radius <= 0.0)
      return;
    double a = std::min(1.0, opacity);
    QRadialGradient rg(0.0, 0.0, 1.0);
    if (dark) {
      uint32_t c0 = tint == 0 ? 0xF5FFCC : 0xFFFCDB;
      uint32_t c1 = tint == 0 ? 0xB8FA59 : 0xFFED6B;
      rg.setColorAt(0.0, rgbAlpha(c0, 1.0));
      rg.setColorAt(0.12, rgbAlpha(c1, 0.90));
      rg.setColorAt(0.38, rgbAlpha(c1, 0.36));
      rg.setColorAt(1.0, rgbAlpha(c1, 0.0));
    } else {
      uint32_t c0 = tint == 0 ? 0x85C71A : 0xEDBD1F;
      uint32_t c1 = tint == 0 ? 0x66A80D : 0xD19908;
      rg.setColorAt(0.0, rgbAlpha(c0, 1.0));
      rg.setColorAt(0.16, rgbAlpha(c1, 0.78));
      rg.setColorAt(0.45, rgbAlpha(c1, 0.30));
      rg.setColorAt(1.0, rgbAlpha(c1, 0.0));
    }
    p.save();
    p.setOpacity(a);
    p.translate(ox + x, oy + y);
    p.scale(radius, radius);
    p.setPen(Qt::NoPen);
    p.setBrush(rg);
    p.drawEllipse(QPointF(0.0, 0.0), 1.0, 1.0);
    if (core > 0.0) {
      double cr = core / radius;
      uint32_t coreHex =
          dark ? (tint == 0 ? 0xF5FFCC : 0xFFFCDB)
               : (tint == 0 ? 0x85C71A : 0xEDBD1F);
      p.setBrush(rgbAlpha(coreHex, 1.0));
      p.drawEllipse(QPointF(0.0, 0.0), cr, cr);
    }
    p.restore();
  };

  int count = static_cast<int>(
      large ? std::clamp(w * h / 20000.0, 14.0, 26.0)
            : std::clamp(w * h / 2200.0, 7.0, 16.0));
  for (int i = 0; i < count; ++i) {
    int base = i * 7919 + 31;
    double period = 6.0 + 4.0 * hash01(base);
    double phase = t / period + hash01(base + 1);
    int cycle = static_cast<int>(std::floor(phase));
    double u = phase - cycle;
    int seed = base + cycle * 131;
    double z = hash01(seed + 2);
    double reach = 6.0 + 10.0 * z;
    double drift = 8.0 + 14.0 * z;
    double driftAngle = hash01(base + 3) * 6.2831853;
    double fx = 0.35 + 0.45 * hash01(base + 4);
    double fy = 0.21 + 0.30 * hash01(base + 5);
    double px = hash01(base + 6) * 6.2831853;
    double py = hash01(base + 7) * 6.2831853;
    double homeX = w * (0.14 + 0.72 * hash01(seed + 8));
    double homeY = h * (0.22 + 0.66 * hash01(seed + 9));
    double cosD = std::cos(driftAngle) * drift * (u - 0.5);
    double sinD = std::sin(driftAngle) * drift * 0.6 * (u - 0.5) - 6.0 * (u - 0.5);

    auto posAt = [&](double when) -> QPointF {
      double x = homeX + reach * std::sin(when * fx + px) +
                 reach * 0.45 * std::sin(when * fy * 1.7 + py) + cosD;
      double y = homeY + reach * 0.62 * std::cos(when * fy + py) +
                 reach * 0.30 * std::sin(when * fx * 1.3 + px) + sinD;
      return {x, y};
    };

    double fade = std::min({1.0, u / 0.16, (1.0 - u) / 0.16});
    double beat = t * (2.2 + 1.4 * hash01(base + 10)) + hash01(base + 11) * 6.2831853;
    double swell = 0.5 + 0.5 * std::sin(beat);
    double glowLevel = 0.3 + 0.7 * swell * swell;
    int tint = hash01(base + 12) < 0.35 ? 1 : 0;

    QPointF pos = posAt(t);
    double opacity = (0.7 + 0.3 * z) * fade * glowLevel * lightAt(pos.y());
    if (opacity > 0.01) {
      for (int j = 5; j >= 1; --j) {
        QPointF tp = posAt(t - j * 0.16);
        shine(tp.x(), tp.y(), (2.0 + 1.4 * z) * (1.0 - 0.12 * j), 0.0,
              opacity * 0.5 * (1.0 - j / 6.0), tint);
      }
      shine(pos.x(), pos.y(), 6.5 + 5.0 * z, 1.2 + 0.7 * z, opacity, tint);
    }
  }

  // Two resting fireflies near the grass
  double restX[2] = {w * 0.13, w * 0.84};
  double restY[2] = {h - 3.5, h - 3.0};
  for (int j = 0; j < 2; ++j) {
    double swell = 0.5 + 0.5 * std::sin(t * (1.3 + 0.5 * j) + j * 2.1);
    shine(restX[j], restY[j], 6.0 + j, 1.1,
          (0.35 + 0.6 * swell * swell) * lightAt(restY[j]), j);
  }
}

void drawGinkgo(QPainter &p, const QRectF &card, bool dark, double t) {
  const double ox = card.left(), oy = card.top();
  const double w = card.width(), h = card.height();
  if (w < 16 || h < 16)
    return;

  const bool large = (w >= 480.0 && h >= 300.0);

  // Dark-mode autumn harvest moon with drifting mist
  if (dark) {
    double r = std::min({large ? 18.0 : 11.0, w * 0.08, h * 0.17});
    if (r >= 2.0) {
      // Position moon in the open upper-right sky clear of the right-aligned header hint.
      double cx = ox + w - (w > 220.0 ? 86.0 : 2.2 * r);
      double cy = oy + (large ? 2.1 : 1.35) * r;
      auto oval = [&](double x, double y, double a, double b, uint32_t hex,
                      double op) {
        p.setPen(Qt::NoPen);
        p.setBrush(rgbAlpha(hex, op * 0.72));
        p.drawEllipse(QPointF(cx + x * r, cy + y * r), a * r, b * r);
      };
      double glow = 0.035 + 0.009 * std::sin(t * 0.8);
      for (int i = 9; i >= 1; --i) {
        double rad = 1.0 + 0.095 * i;
        oval(0, 0, rad, rad, 0xFFBB48, glow);
      }
      oval(0, 0, 1.0, 1.0, 0xEF9B2C, 0.89);
      oval(0, -0.045, 0.95, 0.95, 0xFFEDAF, 0.98);
      oval(-0.1, -0.16, 0.78, 0.78, 0xFFF6D7, 0.48);
      oval(0.43, -0.23, 0.17, 0.14, 0xC88739, 0.16);
      oval(0.24, -0.45, 0.09, 0.09, 0xC88739, 0.13);
      for (int i = 0; i < 2; ++i) {
        double mx = -0.88 + 0.68 * std::sin(t * 0.52 + i * 3.0);
        double my = 0.26 + i * 0.46;
        oval(mx, my, 1.42, 0.085, 0xB1BDDC, 0.58);
        oval(mx + 0.32, my - 0.09, 0.65, 0.12, 0xB1BDDC, 0.55);
        oval(mx - 0.27, my + 0.045, 1.17, 0.042, 0xFFF7E3, 0.85);
      }
    }
  }

  static const QPainterPath fan = [] {
    QPainterPath path;
    path.moveTo(0, 3);
    path.cubicTo(-2, 0, -6, 1, -8, -2);
    path.cubicTo(-7, -5, -5, -5, -4, -6);
    path.cubicTo(-3, -7, -2, -6, -1, -7);
    path.lineTo(0, -3);
    path.lineTo(1, -7);
    path.cubicTo(2, -6, 3, -7, 4, -6);
    path.cubicTo(5, -5, 7, -5, 8, -2);
    path.cubicTo(6, 1, 2, 0, 0, 3);
    path.closeSubpath();
    return path;
  }();

  static const QPainterPath veins = [] {
    QPainterPath path;
    path.moveTo(0, 2); path.lineTo(-5, -3);
    path.moveTo(0, 2); path.lineTo(-2, -6);
    path.moveTo(0, 2); path.lineTo(2, -6);
    path.moveTo(0, 2); path.lineTo(5, -3);
    return path;
  }();

  auto drawLeaf = [&](double x, double y, double sz, double angleRad,
                      double fold, double op, bool amber) {
    if (op <= 0.01)
      return;
    uint32_t col = dark ? (amber ? 0xFFAD36 : 0xFFDB58)
                        : (amber ? 0xD5790C : 0xEBA914);
    p.save();
    p.setOpacity(std::clamp(op, 0.0, 1.0));
    p.translate(ox + x, oy + y);
    p.rotate(angleRad * 180.0 / kPi);
    p.scale(sz * fold, sz);
    p.setPen(Qt::NoPen);
    p.setBrush(rgbAlpha(col, 1.0));
    p.drawPath(fan);
    p.setPen(QPen(rgbAlpha(col, 1.0), 0.8));
    p.drawLine(QPointF(0, 2), QPointF(1, 7));
    p.setPen(QPen(rgbAlpha(0xFFF3AD, 0.65), 0.5));
    p.drawPath(veins);
    p.restore();
  };

  int count = static_cast<int>(
      large ? std::clamp(w * h / 22000.0, 12.0, 26.0)
            : std::clamp(w * h / 3400.0, 5.0, 16.0));
  for (int i = 0; i < count; ++i) {
    double z = (i % 3) * 0.5;
    double phase = t * (0.072 + 0.036 * z) + (i + 0.5) / count;
    double frac = phase - std::floor(phase);
    double wind = t * 1.35 + i * 2.4;
    double x = w * (0.12 + 0.76 * std::fmod(0.37 + i * 0.618034, 1.0)) +
               std::min(18.0, w * 0.1) * std::sin(wind);
    double y = (h + 22.0) * frac - 11.0 + 2.0 * std::sin(2.0 * wind);
    double light = 1.0 - 0.76 * smoothstep(0.18 * h, 0.48 * h, y);
    drawLeaf(x, y, 0.48 + 0.36 * z, 0.85 * std::sin(wind) + i * 2.0,
             0.66 + 0.34 * std::cos(1.6 * wind), (0.65 + 0.3 * z) * light,
             (i % 2) == 1);
  }
  drawLeaf(13.0, h - 5.0, 0.86, -0.7, 1.0, 0.92, true);
  drawLeaf(24.0, h - 4.0, 0.72, 0.9, 1.0, 0.88, false);
}

void drawChristmas(QPainter &p, const QRectF &card, qreal cornerRadius,
                   bool dark, double t) {
  const double ox = card.left(), oy = card.top();
  const double w = card.width(), h = card.height();
  if (w < 16 || h < 12)
    return;

  const bool large = (w >= 480.0 && h >= 300.0);

  // 1. Corner frost mist & needles
  {
    double baseRx = std::min(w * 0.34, large ? 150.0 : 92.0);
    double baseRy = std::min(h * 0.82, large ? 120.0 : 64.0);
    struct Corner {
      double x, y, sx, sy, a, dx, dy;
      int needles;
    };
    const Corner corners[4] = {
        {w, 0, 1.22, 0.98, 1.00, -1, 1, 14},
        {w, h, 1.18, 0.95, 0.95, -1, -1, 12},
        {0, h, 0.95, 0.85, 0.82, 1, -1, 9},
        {0, 0, 0.78, 0.72, 0.52, 1, 1, 5},
    };
    QRadialGradient mist(0.0, 0.0, 1.0);
    if (dark) {
      mist.setColorAt(0.0, rgbAlpha(0xE0F2FF, 0.23));
      mist.setColorAt(0.52, rgbAlpha(0xC2E3FF, 0.085));
      mist.setColorAt(1.0, rgbAlpha(0xC2E3FF, 0.0));
    } else {
      mist.setColorAt(0.0, rgbAlpha(0x75B5EB, 0.25));
      mist.setColorAt(0.52, rgbAlpha(0x9ED1F5, 0.095));
      mist.setColorAt(1.0, rgbAlpha(0x9ED1F5, 0.0));
    }
    for (const auto &cn : corners) {
      p.save();
      p.setOpacity(cn.a);
      p.translate(ox + cn.x, oy + cn.y);
      p.scale(std::max(6.0, baseRx * cn.sx), std::max(6.0, baseRy * cn.sy));
      p.setPen(Qt::NoPen);
      p.setBrush(mist);
      p.drawEllipse(QPointF(0, 0), 1.0, 1.0);
      p.restore();
    }

    double maxReach = std::min({w * 0.16, h * 0.56, large ? 42.0 : 26.0});
    if (maxReach >= 5.0) {
      uint32_t lineCol = dark ? 0xE8F5FF : 0x5C9ED9;
      uint32_t branchCol = dark ? 0xEDF7FF : 0x6BADE6;
      for (int c = 0; c < 4; ++c) {
        const auto &cn = corners[c];
        for (int i = 0; i < cn.needles; ++i) {
          int seed = c * 97 + i * 17 + 13;
          double h0 = hash01(seed), h1 = hash01(seed + 1),
                 h2 = hash01(seed + 2), h3 = hash01(seed + 3),
                 h4 = hash01(seed + 4);
          double x0 = ox + cn.x, y0 = oy + cn.y;
          if (h0 < 0.52) {
            x0 += cn.dx * (h1 * std::min(w * 0.14, 34.0));
            y0 += cn.dy * (h2 * 3.0);
          } else {
            x0 += cn.dx * (h2 * 3.0);
            y0 += cn.dy * (h1 * std::min(h * 0.44, 30.0));
          }
          double ang = 0.14 + 1.28 * h3;
          double vx = cn.dx * std::cos(ang), vy = cn.dy * std::sin(ang);
          double len = maxReach * (0.28 + 0.72 * h4) * cn.a;
          double alpha = (dark ? (0.12 + 0.22 * h2) : (0.16 + 0.23 * h2)) * cn.a;
          double sw = 0.45 + 0.40 * h1;
          p.setPen(QPen(rgbAlpha(lineCol, alpha), sw, Qt::SolidLine,
                        Qt::RoundCap));
          p.drawLine(QPointF(x0, y0), QPointF(x0 + vx * len, y0 + vy * len));
          if (len > 9.5) {
            double mx = x0 + vx * (len * 0.54), my = y0 + vy * (len * 0.54);
            double bLen = len * 0.34;
            double baseAng = std::atan2(vy, vx);
            p.setPen(QPen(rgbAlpha(branchCol, alpha * 0.72), sw * 0.76,
                          Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(mx, my),
                       QPointF(mx + std::cos(baseAng - 0.56) * bLen,
                               my + std::sin(baseAng - 0.56) * bLen));
            p.drawLine(QPointF(mx, my),
                       QPointF(mx + std::cos(baseAng + 0.56) * bLen,
                               my + std::sin(baseAng + 0.56) * bLen));
          }
        }
      }
    }

    // Twinkling corner frost speckles
    p.setPen(Qt::NoPen);
    const int speckleCount = large ? 96 : 60;
    for (int i = 0; i < speckleCount; ++i) {
      int seed = i * 31 + 701;
      double pick = hash01(seed);
      int c = pick < 0.36 ? 0 : (pick < 0.66 ? 1 : (pick < 0.88 ? 2 : 3));
      const auto &cn = corners[c];
      double u = hash01(seed + 1), v = hash01(seed + 2),
             sz = hash01(seed + 3), ph = hash01(seed + 4);
      double px = ox + cn.x + cn.dx * (u * u * std::min(w * 0.24, 68.0) * cn.sx);
      double py = oy + cn.y +
                  cn.dy * (std::pow(v, 1.8) * std::min(h * 0.68, 46.0) * cn.sy);
      double edgeFade = std::clamp(1.0 - (u * 0.58 + v * 0.42), 0.14, 1.0);
      double twinkle =
          0.74 + 0.26 * std::sin(t * (1.1 + 1.9 * sz) + ph * 6.2831853);
      double rad = 0.42 + 0.72 * sz;
      double dotA = (dark ? (0.24 + 0.42 * edgeFade) : (0.28 + 0.38 * edgeFade)) *
                    cn.a * twinkle;
      uint32_t col = dark ? 0xF2FAFF : ((i % 4 == 0) ? 0xFFFFFF : 0x61A6E0);
      if (!dark && (i % 4 == 0))
        dotA = std::min(0.82, dotA * 1.25);
      p.setBrush(rgbAlpha(col, dotA));
      p.drawEllipse(QPointF(px, py), rad, rad);
    }
  }

  // 2. Undulating snowdrift cap along top edge
  {
    double inset = std::min(cornerRadius * 0.62, w * 0.16);
    double x0 = ox + inset, x1 = ox + w - inset;
    double span = x1 - x0;
    if (span >= 12.0) {
      int steps = static_cast<int>(std::clamp(span / 3.5, 16.0, 100.0));
      auto wave = [](double x) {
        return std::clamp(0.54 + 0.21 * std::sin(x * 0.062 + 0.55) +
                              0.15 * std::sin(x * 0.135 + 2.15) +
                              0.10 * std::cos(x * 0.245 + 0.90),
                          0.22, 1.0);
      };
      QPainterPath cap;
      cap.moveTo(x0, oy + 0.5);
      cap.lineTo(x1, oy + 0.5);
      for (int i = steps; i >= 0; --i) {
        double u = static_cast<double>(i) / steps;
        double x = x0 + u * span;
        double taper = smoothstep(0.0, 0.09, u) * smoothstep(1.0, 0.91, u);
        double depth = (1.8 + 4.0 * wave(x - x0)) * taper;
        cap.lineTo(x, oy + 0.5 + depth);
      }
      cap.closeSubpath();

      QLinearGradient cg(0.0, oy, 0.0, oy + 7.5);
      cg.setColorAt(0.0, rgbAlpha(0xFFFFFF, dark ? 0.92 : 0.98));
      cg.setColorAt(0.6, rgbAlpha(dark ? 0xE8F5FF : 0xEDF7FF, 0.88));
      cg.setColorAt(1.0, rgbAlpha(dark ? 0xC2DEF7 : 0xCCE6FA, 0.78));
      p.setPen(QPen(rgbAlpha(dark ? 0xE0F5FF : 0x7DB8E8, dark ? 0.45 : 0.55), 0.75));
      p.setBrush(cg);
      p.drawPath(cap);
    }
  }

  // 3. Drifting snowfall
  {
    int count = static_cast<int>(
        large ? std::clamp(w * h / 8000.0, 32.0, 72.0)
              : std::clamp(w * h / 2400.0, 16.0, 36.0));
    double margin = 6.0;
    double spanW = w + margin * 2.0, spanH = h + margin * 2.0;
    uint32_t haloCol = dark ? 0xD6F0FF : 0x73B8ED;
    uint32_t bodyCol = dark ? 0xF5FCFF : 0x6BB0E8;
    p.setPen(Qt::NoPen);
    for (int i = 0; i < count; ++i) {
      int seed = i * 53 + 1237;
      double x0 = hash01(seed), y0 = hash01(seed + 1), z = hash01(seed + 2);
      double swayPhase = hash01(seed + 3) * 6.2831853;
      double driftSeed = hash01(seed + 4);
      double swayFreq = 0.85 + 1.15 * hash01(seed + 5);
      double vy = 12.0 + 22.0 * z;
      double vx = -3.5 + 8.5 * driftSeed;
      double swayAmp = 3.5 + 6.5 * z;
      double py = std::fmod(y0 * spanH + t * vy, spanH) - margin;
      double px = std::fmod(x0 * spanW + t * vx +
                                std::sin(t * swayFreq + swayPhase) * swayAmp,
                            spanW);
      if (px < 0)
        px += spanW;
      px -= margin;
      double r = 0.72 + 1.38 * z;
      double baseA = (dark ? (0.28 + 0.50 * z) : (0.34 + 0.44 * z)) * 0.85;
      if (z > 0.52) {
        p.setBrush(rgbAlpha(haloCol, baseA * (dark ? 0.28 : 0.34)));
        p.drawEllipse(QPointF(ox + px, oy + py), r * 1.9, r * 1.9);
      }
      p.setBrush(rgbAlpha(bodyCol, baseA));
      p.drawEllipse(QPointF(ox + px, oy + py), r, r);
      if (!dark && z > 0.42) {
        p.setBrush(rgbAlpha(0xFFFFFF, std::min(0.90, baseA * 0.95)));
        p.drawEllipse(QPointF(ox + px, oy + py), r * 0.58, r * 0.58);
      }
    }
  }
}

} // namespace

SeasonalEffect resolveSeasonalEffect(const std::string &effectId,
                                     int effectSeed) {
  if (effectSeed > 0) {
    static constexpr SeasonalEffect kPool[4] = {
        SeasonalEffect::Sakura, SeasonalEffect::Firefly,
        SeasonalEffect::Ginkgo, SeasonalEffect::Christmas};
    return kPool[hourlyEffectIndex(effectSeed, localHourStamp(), 4)];
  }
  if (effectId == "None" || effectId == "none")
    return SeasonalEffect::None;
  if (effectId == "Sakura" || effectId == "effect-sakura")
    return SeasonalEffect::Sakura;
  if (effectId == "Firefly" || effectId == "effect-firefly")
    return SeasonalEffect::Firefly;
  if (effectId == "Ginkgo" || effectId == "effect-ginkgo")
    return SeasonalEffect::Ginkgo;
  if (effectId == "Christmas" || effectId == "effect-christmas")
    return SeasonalEffect::Christmas;
  // Auto default: Christmas during Dec 24-26, otherwise None.
  auto today = QDate::currentDate();
  if (today.month() == 12 && today.day() >= 24 && today.day() <= 26)
    return SeasonalEffect::Christmas;
  return SeasonalEffect::None;
}

const char *seasonalEffectId(SeasonalEffect effect) {
  switch (effect) {
  case SeasonalEffect::Sakura:
    return "Sakura";
  case SeasonalEffect::Firefly:
    return "Firefly";
  case SeasonalEffect::Ginkgo:
    return "Ginkgo";
  case SeasonalEffect::Christmas:
    return "Christmas";
  case SeasonalEffect::None:
    break;
  }
  return "None";
}

QString seasonalEffectLabel(SeasonalEffect effect, bool japanese) {
  switch (effect) {
  case SeasonalEffect::Sakura:
    return japanese ? QStringLiteral("花吹雪") : QStringLiteral("花吹雪");
  case SeasonalEffect::Firefly:
    return japanese ? QStringLiteral("蛍") : QStringLiteral("流萤");
  case SeasonalEffect::Ginkgo:
    return japanese ? QStringLiteral("銀杏") : QStringLiteral("银杏雨");
  case SeasonalEffect::Christmas:
    return japanese ? QStringLiteral("クリスマス") : QStringLiteral("圣诞雪花");
  case SeasonalEffect::None:
    break;
  }
  return japanese ? QStringLiteral("なし") : QStringLiteral("无效果");
}

void paintSeasonalEffect(QPainter &p, const QRectF &cardRect,
                         qreal cornerRadius, SeasonalEffect effect, bool dark,
                         double timeSec) {
  if (effect == SeasonalEffect::None || cardRect.width() < 12 ||
      cardRect.height() < 12)
    return;
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath clip;
  clip.addRoundedRect(cardRect.adjusted(1.0, 1.0, -1.0, -1.0),
                      std::max<qreal>(0.0, cornerRadius - 1.0),
                      std::max<qreal>(0.0, cornerRadius - 1.0));
  p.setClipPath(clip);
  switch (effect) {
  case SeasonalEffect::Sakura:
    drawSakura(p, cardRect, dark, timeSec);
    break;
  case SeasonalEffect::Firefly:
    drawFirefly(p, cardRect, dark, timeSec);
    break;
  case SeasonalEffect::Ginkgo:
    drawGinkgo(p, cardRect, dark, timeSec);
    break;
  case SeasonalEffect::Christmas:
    drawChristmas(p, cardRect, cornerRadius, dark, timeSec);
    break;
  case SeasonalEffect::None:
    break;
  }
  p.restore();
}

} // namespace finput::ui
