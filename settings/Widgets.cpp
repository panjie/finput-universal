#include "CandidateCard.hpp"
#include "Widgets.hpp"
#include <QFontMetrics>
#include <QIcon>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QToolTip>
#include <QVariantAnimation>
#include <algorithm>

namespace finput::ui {

void drawVectorIcon(QPainter &p, IconKind kind, const QRectF &box,
                    const QColor &color, qreal strokeWidth) {
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(color, strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);

  auto sx = [&](qreal x) { return box.left() + x * box.width() / 18.0; };
  auto sy = [&](qreal y) { return box.top() + y * box.height() / 18.0; };
  auto pt = [&](qreal x, qreal y) { return QPointF(sx(x), sy(y)); };
  auto line = [&](qreal x1, qreal y1, qreal x2, qreal y2) {
    p.drawLine(pt(x1, y1), pt(x2, y2));
  };

  switch (kind) {
  case IconKind::Keyboard:
    p.drawRoundedRect(QRectF(pt(1, 4), pt(17, 14)), 1.5, 1.5);
    line(4, 7, 5, 7);
    line(8, 7, 9, 7);
    line(12, 7, 13, 7);
    line(5, 11, 13, 11);
    break;
  case IconKind::Sun:
    p.drawEllipse(QRectF(pt(5, 5), pt(13, 13)));
    line(9, 1, 9, 3.6);
    line(9, 14.4, 9, 17);
    line(1, 9, 3.6, 9);
    line(14.4, 9, 17, 9);
    line(3.3, 3.3, 5.1, 5.1);
    line(12.9, 12.9, 14.7, 14.7);
    line(14.7, 3.3, 12.9, 5.1);
    line(5.1, 12.9, 3.3, 14.7);
    break;
  case IconKind::Moon: {
    QPainterPath moon;
    moon.arcMoveTo(QRectF(pt(3.2, 3.2), pt(14.8, 14.8)), -22);
    moon.arcTo(QRectF(pt(3.2, 3.2), pt(14.8, 14.8)), -22, -252);
    moon.quadTo(pt(7.4, 9.8), pt(14.4, 11.2));
    p.drawPath(moon);
    break;
  }
  case IconKind::Monitor:
    p.drawRoundedRect(QRectF(pt(2, 3), pt(16, 12.2)), 1.4, 1.4);
    line(9, 12.2, 9, 15.2);
    line(6, 15.2, 12, 15.2);
    break;
  case IconKind::WindowGrid:
    p.drawRoundedRect(QRectF(pt(2, 2), pt(16, 16)), 1.5, 1.5);
    line(2, 7, 16, 7);
    line(7, 7, 7, 16);
    break;
  case IconKind::Microphone: {
    p.drawRoundedRect(QRectF(pt(6.5, 2), pt(11.5, 10.5)),
                      box.width() * 2.5 / 18.0, box.height() * 2.5 / 18.0);
    QPainterPath arc;
    arc.arcMoveTo(QRectF(pt(4.5, 4.0), pt(13.5, 13.0)), 180);
    arc.arcTo(QRectF(pt(4.5, 4.0), pt(13.5, 13.0)), 180, 180);
    p.drawPath(arc);
    line(9, 13, 9, 16);
    line(6, 16, 12, 16);
    break;
  }
  case IconKind::PaperDoc: {
    QPainterPath doc;
    doc.moveTo(pt(4, 2));
    doc.lineTo(pt(12, 2));
    doc.lineTo(pt(15, 5));
    doc.lineTo(pt(15, 16));
    doc.lineTo(pt(4, 16));
    doc.closeSubpath();
    p.drawPath(doc);
    line(11.5, 2, 11.5, 5.5);
    line(11.5, 5.5, 15, 5.5);
    line(6.5, 8.5, 12.5, 8.5);
    line(6.5, 11.5, 12.5, 11.5);
    line(6.5, 14, 10, 14);
    break;
  }
  case IconKind::ListLines:
    line(2, 4, 4, 4);
    line(7, 4, 16, 4);
    line(2, 9, 4, 9);
    line(7, 9, 13, 9);
    line(2, 14, 4, 14);
    line(7, 14, 15, 14);
    break;
  case IconKind::Equalizer:
    line(2, 8, 2, 12);
    line(5.5, 4, 5.5, 15);
    line(9, 2, 9, 16.5);
    line(12.5, 6, 12.5, 13);
    line(16, 8, 16, 11);
    break;
  case IconKind::DocPlus:
    p.drawRoundedRect(QRectF(pt(3, 2), pt(15, 16)), 1.4, 1.4);
    line(6, 10, 12, 10);
    line(9, 7, 9, 13);
    break;
  case IconKind::Shuffle: {
    QPainterPath p1;
    p1.moveTo(pt(2, 4.5));
    p1.lineTo(pt(4.5, 4.5));
    p1.cubicTo(pt(9, 4.5), pt(9, 13.5), pt(13.5, 13.5));
    p1.lineTo(pt(16, 13.5));
    p.drawPath(p1);
    line(13.2, 11, 16, 13.5);
    line(13.2, 16, 16, 13.5);
    QPainterPath p2;
    p2.moveTo(pt(2, 13.5));
    p2.lineTo(pt(4.5, 13.5));
    p2.quadTo(pt(6.2, 13.5), pt(7.2, 11.6));
    p.drawPath(p2);
    QPainterPath p3;
    p3.moveTo(pt(10.8, 6.4));
    p3.quadTo(pt(11.8, 4.5), pt(13.5, 4.5));
    p3.lineTo(pt(16, 4.5));
    p.drawPath(p3);
    line(13.2, 2, 16, 4.5);
    line(13.2, 7, 16, 4.5);
    break;
  }
  case IconKind::Ban:
    p.drawEllipse(QRectF(pt(2.5, 2.5), pt(15.5, 15.5)));
    line(4.5, 4.5, 13.5, 13.5);
    break;
  case IconKind::Sakura: {
    for (int i = 0; i < 5; ++i) {
      double a = (-90.0 + i * 72.0) * 3.14159265 / 180.0;
      double cx = 9.0 + std::cos(a) * 4.5;
      double cy = 9.0 + std::sin(a) * 4.5;
      p.drawEllipse(QRectF(pt(cx - 2.2, cy - 2.2), pt(cx + 2.2, cy + 2.2)));
    }
    break;
  }
  case IconKind::Firefly: {
    QPainterPath star;
    star.moveTo(pt(9, 2));
    star.quadTo(pt(9.8, 8.2), pt(16, 9));
    star.quadTo(pt(9.8, 9.8), pt(9, 16));
    star.quadTo(pt(8.2, 9.8), pt(2, 9));
    star.quadTo(pt(8.2, 8.2), pt(9, 2));
    p.drawPath(star);
    break;
  }
  case IconKind::Ginkgo: {
    QPainterPath leaf;
    leaf.moveTo(pt(9, 12.5));
    leaf.cubicTo(pt(5.5, 11.5), pt(3, 8.5), pt(3.5, 5.5));
    leaf.cubicTo(pt(5.5, 3.2), pt(7.5, 4.0), pt(9, 6.2));
    leaf.cubicTo(pt(10.5, 4.0), pt(12.5, 3.2), pt(14.5, 5.5));
    leaf.cubicTo(pt(15, 8.5), pt(12.5, 11.5), pt(9, 12.5));
    p.drawPath(leaf);
    line(9, 12.5, 9, 16);
    break;
  }
  case IconKind::Snowflake:
    line(9, 2.2, 9, 15.8);
    line(3.1, 5.6, 14.9, 12.4);
    line(14.9, 5.6, 3.1, 12.4);
    line(7.4, 3.8, 9, 5.4);
    line(10.6, 3.8, 9, 5.4);
    line(7.4, 14.2, 9, 12.6);
    line(10.6, 14.2, 9, 12.6);
    break;
  case IconKind::Folder: {
    QPainterPath folder;
    folder.moveTo(pt(2.0, 4.5));
    folder.quadTo(pt(2.0, 3.2), pt(3.3, 3.2));
    folder.lineTo(pt(7.3, 3.2));
    folder.lineTo(pt(9.0, 5.1));
    folder.lineTo(pt(14.7, 5.1));
    folder.quadTo(pt(16.0, 5.1), pt(16.0, 6.4));
    folder.lineTo(pt(16.0, 13.5));
    folder.quadTo(pt(16.0, 14.8), pt(14.7, 14.8));
    folder.lineTo(pt(3.3, 14.8));
    folder.quadTo(pt(2.0, 14.8), pt(2.0, 13.5));
    folder.closeSubpath();
    p.drawPath(folder);
    break;
  }
  case IconKind::Download:
    line(9.0, 2.5, 9.0, 11.8);
    line(5.4, 8.5, 9.0, 12.2);
    line(9.0, 12.2, 12.6, 8.5);
    line(3.2, 15.4, 14.8, 15.4);
    break;
  case IconKind::Refresh: {
    QPainterPath arc;
    QRectF r(pt(3.1, 3.1), pt(14.9, 14.9));
    arc.arcMoveTo(r, -5);
    arc.arcTo(r, -5, -310);
    p.drawPath(arc);
    line(13.5, 2.3, 13.5, 5.4);
    line(13.5, 5.4, 10.4, 5.4);
    break;
  }
  case IconKind::Trash: {
    line(3.2, 5.1, 14.8, 5.1);
    QPainterPath cap;
    cap.moveTo(pt(6.7, 5.1));
    cap.lineTo(pt(6.7, 3.5));
    cap.quadTo(pt(6.7, 2.7), pt(7.6, 2.7));
    cap.lineTo(pt(10.4, 2.7));
    cap.quadTo(pt(11.3, 2.7), pt(11.3, 3.5));
    cap.lineTo(pt(11.3, 5.1));
    p.drawPath(cap);
    QPainterPath body;
    body.moveTo(pt(4.9, 5.1));
    body.lineTo(pt(5.7, 14.8));
    body.quadTo(pt(5.8, 15.9), pt(6.8, 15.9));
    body.lineTo(pt(11.2, 15.9));
    body.quadTo(pt(12.2, 15.9), pt(12.3, 14.8));
    body.lineTo(pt(13.1, 5.1));
    p.drawPath(body);
    line(7.5, 8.2, 7.5, 12.8);
    line(10.5, 8.2, 10.5, 12.8);
    break;
  }
  case IconKind::None:
    break;
  }
  p.restore();
}

QIcon makeVectorIcon(IconKind kind, const QColor &color, int size,
                     qreal strokeWidth) {
  const qreal dpr = 2.0;
  QPixmap pm(int(size * dpr), int(size * dpr));
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  drawVectorIcon(p, kind, QRectF(0.5, 0.5, size - 1.0, size - 1.0), color,
                 strokeWidth);
  return QIcon(pm);
}

VoiceRadioButton::VoiceRadioButton(QWidget *parent) : QPushButton(parent) {
  setFixedSize(18, 18);
  setFlat(true);
  setStyleSheet("background: transparent; border: none; padding: 0;");
}

void VoiceRadioButton::setModelState(bool isInstalled, bool isActive) {
  installed = isInstalled;
  active = isActive;
  update();
}

void VoiceRadioButton::setPaletteColors(const Palette &p) {
  pal = p;
  update();
}

void VoiceRadioButton::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  QColor ring = active ? pal.accent : (installed ? pal.soft : pal.line);
  p.setPen(QPen(ring, 1.5));
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(QRectF(1.0, 1.0, 16.0, 16.0));
  if (active) {
    p.setPen(Qt::NoPen);
    p.setBrush(pal.accent);
    p.drawEllipse(QRectF(5.0, 5.0, 8.0, 8.0));
  }
}

// --- BrandLogoWidget ---

BrandLogoWidget::BrandLogoWidget(QWidget *parent)
    : QWidget(parent), fillColor("#D6EDAE") {
  setFixedSize(30, 30);
}

void BrandLogoWidget::setColor(const QColor &c) {
  fillColor = c;
  update();
}

void BrandLogoWidget::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(fillColor);
  // Exact Finput mark: M 0,0 H 30 V 7 H 9 V 12 H 23 V 19 H 9 V 30 H 0 Z
  QPolygonF poly;
  poly << QPointF(0, 0) << QPointF(30, 0) << QPointF(30, 7) << QPointF(9, 7)
       << QPointF(9, 12) << QPointF(23, 12) << QPointF(23, 19) << QPointF(9, 19)
       << QPointF(9, 30) << QPointF(0, 30);
  p.drawPolygon(poly);
}

// --- NavRailButton ---

NavRailButton::NavRailButton(IconKind icon, const QString &label,
                             QWidget *parent)
    : QPushButton(label, parent), iconKind(icon) {
  setCursor(Qt::PointingHandCursor);
  setFixedHeight(42);
  setFlat(true);
}

void NavRailButton::setActive(bool on) {
  if (active != on) {
    active = on;
    update();
  }
}

void NavRailButton::setPaletteColors(const Palette &p) {
  pal = p;
  update();
}

void NavRailButton::enterEvent(QEnterEvent *ev) {
  hovered = true;
  update();
  QPushButton::enterEvent(ev);
}

void NavRailButton::leaveEvent(QEvent *ev) {
  hovered = false;
  update();
  QPushButton::leaveEvent(ev);
}

void NavRailButton::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  if (active || hovered) {
    p.setPen(Qt::NoPen);
    p.setBrush(pal.railActive);
    p.drawRoundedRect(rect().adjusted(0, 1, 0, -1), 7, 7);
  }

  const QColor fg = active ? pal.railOn : pal.railSoft;
  QRectF iconBox(13, (height() - 18) / 2.0, 18, 18);
  drawVectorIcon(p, iconKind, iconBox, fg, 1.45);

  QFont f = font();
  f.setPixelSize(14);
  f.setWeight(active ? QFont::DemiBold : QFont::Normal);
  p.setFont(f);
  p.setPen(fg);
  QRect textRect(43, 0, width() - 50, height());
  p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, text());
}

// --- ToggleSwitch ---

ToggleSwitch::ToggleSwitch(QWidget *parent) : QCheckBox(parent) {
  setCursor(Qt::PointingHandCursor);
  setFixedSize(38, 22);
  anim = new QVariantAnimation(this);
  anim->setDuration(120);
  anim->setEasingCurve(QEasingCurve::OutCubic);
  connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    knobPos = v.toReal();
    update();
  });
  connect(this, &QCheckBox::toggled, this, [this](bool on) {
    anim->stop();
    anim->setStartValue(knobPos);
    anim->setEndValue(on ? 1.0 : 0.0);
    anim->start();
  });
}

void ToggleSwitch::setPaletteColors(const Palette &p) {
  pal = p;
  knobPos = isChecked() ? 1.0 : 0.0;
  update();
}

void ToggleSwitch::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  if (!isEnabled())
    p.setOpacity(0.5);

  QColor track = isChecked() ? pal.accent : pal.soft;
  p.setPen(Qt::NoPen);
  p.setBrush(track);
  p.drawRoundedRect(QRectF(0, 0, 38, 22), 11, 11);

  qreal x = 3.0 + knobPos * 16.0;
  QColor knob = isChecked() ? pal.onAccent : QColor(Qt::white);
  p.setBrush(knob);
  p.drawEllipse(QRectF(x, 3.0, 16.0, 16.0));
}

// --- PillSegmentGroup ---

PillSegmentGroup::PillSegmentGroup(QWidget *parent) : QWidget(parent) {
  setMouseTracking(true);
  setCursor(Qt::PointingHandCursor);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void PillSegmentGroup::setOptions(std::vector<PillOption> opts) {
  options = std::move(opts);
  updateGeometry();
  update();
}

void PillSegmentGroup::setOptionTooltip(const QString &id, const QString &tip) {
  for (auto &o : options) {
    if (o.id == id) {
      o.tooltip = tip;
      break;
    }
  }
}

void PillSegmentGroup::setOptionEnabled(const QString &id, bool enabled) {
  for (size_t i = 0; i < options.size(); ++i) {
    if (options[i].id == id) {
      if (options[i].enabled != enabled) {
        options[i].enabled = enabled;
        if (!enabled && hoveredIdx == static_cast<int>(i))
          hoveredIdx = -1;
        update();
      }
      break;
    }
  }
}

bool PillSegmentGroup::isOptionEnabled(const QString &id) const {
  for (const auto &o : options) {
    if (o.id == id)
      return o.enabled;
  }
  return false;
}

void PillSegmentGroup::setSelectedId(const QString &id) {
  if (selectedId != id) {
    selectedId = id;
    update();
  }
}

void PillSegmentGroup::setPaletteColors(const Palette &p) {
  pal = p;
  update();
}

int PillSegmentGroup::itemWidth(int idx) const {
  if (idx < 0 || idx >= static_cast<int>(options.size()))
    return 34;
  const auto &opt = options[idx];
  if (opt.isSwatch || opt.icon != IconKind::None || opt.text.size() <= 1)
    return 34;
  QFont f = font();
  f.setPixelSize(15);
  f.setWeight(QFont::Medium);
  return std::max(34, QFontMetrics(f).horizontalAdvance(opt.text) + 18);
}

QSize PillSegmentGroup::sizeHint() const {
  int total = 0;
  for (int i = 0; i < static_cast<int>(options.size()); ++i)
    total += itemWidth(i);
  return {std::max(34, total) + 8, 36};
}

QRect PillSegmentGroup::itemRect(int idx) const {
  int x = 4;
  for (int i = 0; i < idx && i < static_cast<int>(options.size()); ++i)
    x += itemWidth(i);
  return QRect(x, 4, itemWidth(idx), 28);
}

int PillSegmentGroup::hitIndex(const QPoint &pt) const {
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    if (itemRect(i).contains(pt))
      return i;
  }
  return -1;
}

void PillSegmentGroup::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  p.setPen(QPen(pal.line, 1.0));
  p.setBrush(pal.pillTrack);
  p.drawRoundedRect(QRectF(0.5, 0.5, width() - 1.0, height() - 1.0), 18, 18);

  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    const auto &opt = options[i];
    const bool optEnabled = isEnabled() && opt.enabled;
    const bool sel = (opt.id == selectedId);
    const bool hov = optEnabled && (i == hoveredIdx);
    const QRect r = itemRect(i);

    p.save();
    if (!optEnabled)
      p.setOpacity(0.32);

    if (sel) {
      p.setPen(QPen(pal.pillActiveBorder, 1.0));
      p.setBrush(pal.pillActive);
      p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
    } else if (hov) {
      p.setPen(Qt::NoPen);
      p.setBrush(pal.pillHover);
      p.drawRoundedRect(r, 14, 14);
    }

    if (opt.isSwatch) {
      const auto &stops = pal.dark ? opt.swatchDarkStops : opt.swatchLightStops;
      const QRectF dotRect(r.center().x() - 7.0, r.center().y() - 7.0, 14.0,
                           14.0);
      if (stops.size() >= 2) {
        QLinearGradient grad(dotRect.topLeft(), dotRect.bottomRight());
        for (size_t k = 0; k < stops.size(); ++k) {
          grad.setColorAt(double(k) / double(stops.size() - 1), stops[k]);
        }
        p.setBrush(grad);
        QColor rim = pal.line;
        rim.setAlphaF(0.65);
        p.setPen(QPen(rim, 0.75));
      } else {
        p.setBrush(stops.size() == 1 ? stops.front()
                                     : (pal.dark ? opt.swatchDark
                                                 : opt.swatchLight));
        p.setPen(Qt::NoPen);
      }
      p.drawEllipse(dotRect);
    } else if (opt.icon != IconKind::None) {
      QColor fg = (sel || hov) ? pal.ink : pal.soft;
      QRectF box(r.center().x() - 8.0, r.center().y() - 8.0, 16, 16);
      drawVectorIcon(p, opt.icon, box, fg, 1.4);
    } else {
      QFont f = font();
      f.setPixelSize(15);
      f.setWeight(QFont::Medium);
      p.setFont(f);
      p.setPen((sel || hov) ? pal.ink : pal.soft);
      p.drawText(r, Qt::AlignCenter, opt.text);
    }
    p.restore();
  }
}

void PillSegmentGroup::mouseMoveEvent(QMouseEvent *ev) {
  int idx = hitIndex(ev->position().toPoint());
  if (idx >= 0 && !options[idx].enabled)
    idx = -1;
  if (idx != hoveredIdx) {
    hoveredIdx = idx;
    update();
    if (idx >= 0 && !options[idx].tooltip.isEmpty())
      setToolTip(options[idx].tooltip);
    else
      setToolTip({});
  }
}

void PillSegmentGroup::leaveEvent(QEvent *) {
  if (hoveredIdx != -1) {
    hoveredIdx = -1;
    update();
  }
}

void PillSegmentGroup::mousePressEvent(QMouseEvent *ev) {
  if (ev->button() != Qt::LeftButton)
    return;
  int idx = hitIndex(ev->position().toPoint());
  if (idx >= 0 && options[idx].enabled) {
    selectedId = options[idx].id;
    update();
    emit activated(selectedId);
  }
}

// --- SegmentGroup ---

SegmentGroup::SegmentGroup(QWidget *parent) : QWidget(parent) {
  setMouseTracking(true);
  setCursor(Qt::PointingHandCursor);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void SegmentGroup::setItems(std::vector<std::pair<int, QString>> list) {
  items = std::move(list);
  itemEnabled.assign(items.size(), true);
  updateGeometry();
  update();
}

void SegmentGroup::setItemEnabled(int value, bool enabled) {
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].first == value) {
      if (i < itemEnabled.size() && itemEnabled[i] != enabled) {
        itemEnabled[i] = enabled;
        if (!enabled && hoveredIdx == static_cast<int>(i))
          hoveredIdx = -1;
        update();
      }
      break;
    }
  }
}

bool SegmentGroup::isItemEnabled(int value) const {
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].first == value)
      return i < itemEnabled.size() ? itemEnabled[i] : true;
  }
  return false;
}

void SegmentGroup::setCurrentValue(int value) {
  if (currentVal != value) {
    currentVal = value;
    update();
  }
}

void SegmentGroup::setPaletteColors(const Palette &p) {
  pal = p;
  update();
}

QSize SegmentGroup::sizeHint() const {
  int n = static_cast<int>(items.size());
  return {std::max(1, n) * 34 + 6, 30};
}

QRect SegmentGroup::itemRect(int idx) const {
  return QRect(3 + idx * 34, 3, 34, 24);
}

int SegmentGroup::hitIndex(const QPoint &pt) const {
  for (int i = 0; i < static_cast<int>(items.size()); ++i) {
    if (itemRect(i).contains(pt))
      return i;
  }
  return -1;
}

void SegmentGroup::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  p.setPen(Qt::NoPen);
  p.setBrush(pal.canvas);
  p.drawRoundedRect(rect(), 7, 7);

  QFont f = font();
  f.setPixelSize(13.5);
  f.setWeight(QFont::Medium);
  p.setFont(f);

  for (int i = 0; i < static_cast<int>(items.size()); ++i) {
    const bool enabled =
        isEnabled() && (static_cast<size_t>(i) >= itemEnabled.size() ||
                        itemEnabled[i]);
    const bool sel = (items[i].first == currentVal);
    const bool hov = enabled && (i == hoveredIdx);
    const QRect r = itemRect(i);

    p.save();
    if (!enabled)
      p.setOpacity(0.35);

    if (sel) {
      p.setBrush(pal.accent);
      p.drawRoundedRect(r, 5, 5);
      p.setPen(pal.onAccent);
    } else if (hov) {
      p.setBrush(pal.line);
      p.drawRoundedRect(r, 5, 5);
      p.setPen(pal.ink);
    } else {
      p.setPen(pal.soft);
    }
    p.drawText(r, Qt::AlignCenter, items[i].second);
    p.restore();
    p.setPen(Qt::NoPen);
  }
}

void SegmentGroup::mouseMoveEvent(QMouseEvent *ev) {
  int idx = hitIndex(ev->position().toPoint());
  if (idx >= 0 && static_cast<size_t>(idx) < itemEnabled.size() &&
      !itemEnabled[idx])
    idx = -1;
  if (idx != hoveredIdx) {
    hoveredIdx = idx;
    update();
  }
}

void SegmentGroup::leaveEvent(QEvent *) {
  if (hoveredIdx != -1) {
    hoveredIdx = -1;
    update();
  }
}

void SegmentGroup::mousePressEvent(QMouseEvent *ev) {
  if (ev->button() != Qt::LeftButton)
    return;
  int idx = hitIndex(ev->position().toPoint());
  if (idx >= 0 &&
      (static_cast<size_t>(idx) >= itemEnabled.size() || itemEnabled[idx])) {
    currentVal = items[idx].first;
    update();
    emit valueChanged(currentVal);
  }
}

// --- CandidatePreviewWidget ---

CandidatePreviewWidget::CandidatePreviewWidget(QWidget *parent)
    : QWidget(parent) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
  animClock.start();
  connect(&animTimer, &QTimer::timeout, this, [this]() {
    if (isVisible() &&
        (effect != SeasonalEffect::None ||
         (themeRuntime && themeRuntime->wantsAnimation())))
      update();
  });
}

void CandidatePreviewWidget::setPaletteColors(const Palette &p) {
  pal = p;
  update();
}

void CandidatePreviewWidget::setPreviewOptions(const QString &font, int sizePt,
                                               bool horiz, int lineCount,
                                               int perLine, SeasonalEffect fx,
                                               ThemeRuntime *runtime) {
  fontFamily = font.isEmpty() ? "Noto Sans CJK SC Light" : font;
  fontSizePt = std::clamp(sizePt, 9, 20);
  horizontal = horiz;
  lines = std::clamp(lineCount, 1, 3);
  pageSize = std::clamp(perLine, 3, 9);
  effect = fx;
  themeRuntime = runtime;
  bool animate = effect != SeasonalEffect::None ||
                 (themeRuntime && themeRuntime->wantsAnimation());
  if (animate) {
    int ms = themeRuntime ? themeRuntime->animationIntervalMs() : 40;
    if (!animTimer.isActive() || animTimer.interval() != ms)
      animTimer.start(ms);
  } else {
    animTimer.stop();
  }
  updateGeometry();
  update();
}

QSize CandidatePreviewWidget::sizeHint() const {
  int rows = horizontal ? lines : std::min(pageSize, 7);
  QMargins outer =
      themeRuntime ? themeRuntime->outerMargins(pal.dark) : QMargins();
  int h = 110 + outer.top() + outer.bottom() + rows * (fontSizePt + 18);
  return {520, std::clamp(h, 176, 400)};
}

void CandidatePreviewWidget::paintEvent(QPaintEvent *) {
  static const char *kSamples[] = {
      "紙",   "神",   "髪",   "加味", "上",   "かみ", "カミ", "噛み", "香美",
      "下",   "紙面", "神話", "髪型", "加盟", "上紙", "噛む", "香り", "加味料",
      "紙袋", "神前", "髪留め", "上噛み", "香美町", "紙粘土", "神楽", "上加味", "上香美"};

  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  // Rounded Stage background with 14x14 GridDot pattern (exact Settings.xaml)
  QPainterPath stagePath;
  stagePath.addRoundedRect(QRectF(0.5, 0.5, width() - 1.0, height() - 1.0), 13, 13);
  p.fillPath(stagePath, pal.stage);

  p.save();
  p.setClipPath(stagePath);
  p.setPen(Qt::NoPen);
  p.setBrush(pal.gridDot);
  for (int y = 2; y < height(); y += 14) {
    for (int x = 2; x < width(); x += 14) {
      p.drawEllipse(QPointF(x, y), 0.9, 0.9);
    }
  }

  // Composition line: この 紙(accent underlined) に書く。
  QFont sentFont(fontFamily);
  sentFont.setPixelSize(26);
  p.setFont(sentFont);
  QFontMetrics sfm(sentFont);
  int x = 22;
  int baseline = 44;

  p.setPen(pal.ink);
  p.drawText(x, baseline, "この");
  x += sfm.horizontalAdvance("この");

  int accentW = sfm.horizontalAdvance("紙");
  p.setPen(pal.accent);
  p.drawText(x, baseline, "紙");
  p.drawLine(x, baseline + 3, x + accentW, baseline + 3);
  x += accentW;

  p.setPen(pal.ink);
  p.drawText(x, baseline, "に書く。");

  QStringList words;
  for (int i = 0; i < lines * pageSize; ++i)
    words.append(QString::fromUtf8(kSamples[i]));
  CandidateCard card(words, fontFamily, fontSizePt, horizontal, pageSize, 920);
  QMargins outer =
      themeRuntime ? themeRuntime->outerMargins(pal.dark) : QMargins();
  QSize total = card.totalSize(outer);
  const double topY = outer.top() > 0 ? 52.0 : 62.0;
  const double leftX = std::max(10.0, 22.0 - outer.left());
  const auto scale =
      std::min({1.0, (width() - leftX - 16.0) / total.width(),
                (height() - topY - 12.0) / total.height()});
  p.translate(leftX, topY);
  p.scale(scale, scale);
  card.paint(p, pal, "紙", words, 0, -1, effect, animClock.elapsed() * 0.001,
             themeRuntime, outer);
  p.restore();
}

// --- ImmersivePreviewWidget ---

ImmersivePreviewWidget::ImmersivePreviewWidget(QWidget *parent)
    : QWidget(parent) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void ImmersivePreviewWidget::setPreviewOptions(const QString &font, int sizePt,
                                               const QString &stamp,
                                               const QString &sample) {
  fontFamily = font.isEmpty() ? "Noto Serif CJK SC" : font;
  fontSizePt = std::clamp(sizePt, 14, 40);
  stampText = stamp;
  sampleText = sample;
  update();
}

void ImmersivePreviewWidget::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  // Outer dark frame (#11100E, border #2A2721, radius 12)
  p.setPen(QPen(QColor("#2A2721"), 1.0));
  p.setBrush(QColor("#11100E"));
  p.drawRoundedRect(QRectF(0.5, 0.5, width() - 1.0, height() - 1.0), 12, 12);

  // Inner centered A4 dark paper (#1C1B18, border #312D26)
  int innerW = std::min(420, width() - 48);
  int innerX = (width() - innerW) / 2;
  QRectF paper(innerX, 18, innerW, height() - 36);
  p.setPen(QPen(QColor("#312D26"), 1.0));
  p.setBrush(QColor("#1C1B18"));
  p.drawRoundedRect(paper, 2, 2);

  // Meta header
  QFont metaFont("Noto Sans SC");
  metaFont.setPixelSize(11);
  p.setFont(metaFont);
  p.setPen(QColor("#7E776B"));
  p.drawText(QRectF(paper.left() + 26, paper.top() + 16, innerW - 100, 18),
             Qt::AlignVCenter | Qt::AlignLeft,
             QString("%1 · %2 pt").arg(fontFamily).arg(fontSizePt));
  p.setPen(QColor("#6F675A"));
  p.drawText(QRectF(paper.right() - 80, paper.top() + 16, 54, 18),
             Qt::AlignVCenter | Qt::AlignRight, stampText);

  // Double gold-brown hairline
  qreal ruleY = paper.top() + 40;
  p.setPen(QPen(QColor("#463E32"), 1.0));
  p.drawLine(QPointF(paper.left() + 26, ruleY),
             QPointF(paper.right() - 26, ruleY));
  p.setPen(QPen(QColor("#2C2821"), 1.0));
  p.drawLine(QPointF(paper.left() + 26, ruleY + 3),
             QPointF(paper.right() - 26, ruleY + 3));

  // Sample text
  QFont bodyFont(fontFamily);
  bodyFont.setPointSize(std::clamp(fontSizePt * 7 / 10, 11, 22));
  p.setFont(bodyFont);
  p.setPen(QColor("#EBE3D4"));
  p.drawText(QRectF(paper.left() + 26, ruleY + 14, innerW - 52,
                    paper.bottom() - ruleY - 26),
             Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, sampleText);
}

} // namespace finput::ui
