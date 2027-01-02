#pragma once
#include "desktop.hpp"
#include "ShellPanel.hpp"
#include "GnomeAppearance.hpp"
#include "ThemePlugin.hpp"
#include "settings.hpp"
#include "voice/overlay_spec.hpp"
#include "voice/spectrum.hpp"
#include <QColor>
#include <QCursor>
#include <QElapsedTimer>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRasterWindow>
#include <QScreen>
#include <QSocketNotifier>
#include <QStyleHints>
#include <QTimer>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <unistd.h>
#ifdef FINPUT_LAYER
#include <LayerShellQt/Window>
#endif

namespace finput {

enum class VoiceOverlayState {
  Hidden,
  Loading,
  RecordingHold,
  RecordingToggle,
  Transcribing,
  Preview,
  Notice
};

class VoiceOverlayWindow final : public QRasterWindow {
  using Spec = voice::OverlaySpec;
  static constexpr size_t kSpectrumBands = voice::kSpectrumBands;
  static constexpr int kAnimIntervalMs = Spec::kAnimIntervalMs;
  static constexpr qreal kMargin = Spec::kMarginDip;
  static constexpr qreal kPillHeight = Spec::kPillHeightDip;

  ShellPanel *shell;
  qint64 lastAppearanceCheck = 0;
  Settings settings;
  uint64_t settingsStamp = 0;
  uint64_t themesStamp = 0;
  ui::Palette pal;
  ui::ThemeRuntime themeRuntime;
  bool dark = false;

  QString position = "bottom";
  QString languageCode = "auto";
  QString languageBadge = "自动";
  bool japaneseUi = false;

  VoiceOverlayState state = VoiceOverlayState::Hidden;
  VoiceOverlayState renderState = VoiceOverlayState::Hidden;
  QString messageText;
  std::array<float, kSpectrumBands> targetLevels{};
  std::array<float, kSpectrumBands> displayLevels{};
  float targetRms = 0.0f;
  float displayRms = 0.0f;

  QElapsedTimer clock;
  qint64 stateStartMs = 0;
  qint64 recordStartMs = 0;
  qint64 readyBurstMs = 0;
  qint64 fadeStartMs = 0;
  bool fadingOut = false;

  QTimer animTimer;
  QTimer autoHideTimer;
  std::unique_ptr<QSocketNotifier> socket;
  QByteArray readBuf;
  int lastAnchorTop = -1;
  QSize lastSize;
#ifdef FINPUT_LAYER
  LayerShellQt::Window *layer = nullptr;
#endif

  static QColor withAlpha(QColor c, qreal a) {
    c.setAlphaF(std::clamp(a, 0.0, 1.0));
    return c;
  }

  static QColor lerpColor(const QColor &a, const QColor &b, qreal t) {
    t = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                            a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t,
                            a.alphaF() + (b.alphaF() - a.alphaF()) * t);
  }

  static qreal easeOutCubic(qreal t) {
    return static_cast<qreal>(Spec::easeOutCubic(static_cast<float>(t)));
  }

  QFont mainFont() const {
    QString family = QString::fromStdString(settings.candidateFont);
    if (family.isEmpty())
      family = "Noto Sans CJK SC";
    QFont f(family);
    f.setPixelSize(14);
    f.setWeight(QFont::Normal);
    return f;
  }

  QFont badgeFont() const {
    QString family = QString::fromStdString(settings.candidateFont);
    if (family.isEmpty())
      family = "Noto Sans CJK SC";
    QFont f(family);
    f.setPixelSize(12);
    f.setWeight(QFont::DemiBold);
    return f;
  }

  void updateLanguageBadge() {
    if (languageCode == "zh")
      languageBadge = QStringLiteral("中");
    else if (languageCode == "ja")
      languageBadge = QStringLiteral("日");
    else if (languageCode == "en")
      languageBadge = QStringLiteral("EN");
    else if (languageCode == "follow")
      languageBadge = japaneseUi ? QStringLiteral("連動") : QStringLiteral("联动");
    else
      languageBadge = japaneseUi ? QStringLiteral("自動") : QStringLiteral("自动");
  }

  QString statusLabel(VoiceOverlayState s) const {
    switch (s) {
    case VoiceOverlayState::Loading:
      return japaneseUi ? QStringLiteral("準備中…") : QStringLiteral("准备中…");
    case VoiceOverlayState::Transcribing:
      return japaneseUi ? QStringLiteral("認識中…") : QStringLiteral("正在识别…");
    case VoiceOverlayState::RecordingHold:
    case VoiceOverlayState::RecordingToggle:
    case VoiceOverlayState::Preview:
    case VoiceOverlayState::Notice:
      return messageText;
    default:
      return {};
    }
  }

  qreal measureBadgeWidth(const QString &badge) const {
    if (badge.isEmpty())
      return 48.0;
    QFontMetricsF fm(badgeFont());
    return std::max<qreal>(34.0, fm.horizontalAdvance(badge) + 16.0);
  }

  qreal measureMessageWidth(const QString &msg) const {
    if (msg.isEmpty())
      return 120.0;
    QFontMetricsF fm(mainFont());
    return fm.horizontalAdvance(msg);
  }

  void syncAppearance(bool force = false) {
    auto path = defaultSettingsPath();
    auto stamp = settingsFileStamp(path);
    auto tdir = userThemesDir(path);
    auto tstamp = ui::themesDirStamp(tdir);
    if (!force && stamp == settingsStamp && tstamp == themesStamp)
      return;
    const bool preferencesChanged = stamp != settingsStamp;
    settingsStamp = stamp;
    themesStamp = tstamp;
    settings = stamp ? loadSettings(path) : Settings{};
    dark = settings.theme == "Dark" ||
           (settings.theme == "System" && (shell ? shell->dark : ui::isSystemDark()));
    themeRuntime.sync(settings, tdir, dark, tstamp);
    pal = themeRuntime.palette();
    // A delayed desktop theme notification must not undo the active
    // dictation session's explicit position or resolved language.
    if (renderState == VoiceOverlayState::Hidden || preferencesChanged) {
      position = settings.voiceOverlayPosition == "top" ? "top" : "bottom";
      languageCode = QString::fromStdString(settings.voiceLanguage);
      japaneseUi = ui::isJapaneseUi(settings.uiLanguage);
      updateLanguageBadge();
    }
  }

  struct LayoutMetrics {
    qreal pillWidth = 264.0;
    qreal badgeW = 48.0;
    qreal overhangPad = 0.0;
    int totalW = 292;
    int totalH = 74;
    QString rightText;
    QString label;
    bool isRec = false;
  };

  LayoutMetrics computeLayout(qint64 nowMs) const {
    LayoutMetrics m;
    m.isRec = renderState == VoiceOverlayState::RecordingHold ||
              renderState == VoiceOverlayState::RecordingToggle;
    m.rightText = languageBadge;
    if (m.isRec) {
      const unsigned secs = static_cast<unsigned>(std::max<qint64>(0, nowMs - recordStartMs) / 1000);
      m.rightText = QString("%1 · %2:%3")
                        .arg(languageBadge)
                        .arg(secs / 60U)
                        .arg(secs % 60U, 2, 10, QChar('0'));
    }
    m.badgeW = measureBadgeWidth(m.rightText);
    m.label = statusLabel(renderState);

    if (renderState == VoiceOverlayState::Preview || renderState == VoiceOverlayState::Notice) {
      const qreal msgW = measureMessageWidth(m.label);
      m.pillWidth = std::clamp<qreal>(msgW + 84.0, 220.0, 420.0);
    } else if (m.isRec && !m.label.isEmpty()) {
      m.pillWidth = std::clamp<qreal>(measureMessageWidth(m.label) + m.badgeW + 86.0, 264.0, 520.0);
    } else if (renderState == VoiceOverlayState::Loading ||
               renderState == VoiceOverlayState::Transcribing) {
      const qreal msgW = measureMessageWidth(m.label);
      m.pillWidth = std::clamp<qreal>(msgW + m.badgeW + 86.0, 232.0, 340.0);
    } else if (m.isRec) {
      const qreal rawW = std::max<qreal>(264.0, m.badgeW + 206.0);
      m.pillWidth = std::ceil(rawW / 16.0) * 16.0;
    }

    if (themeRuntime.hasLuaOverlay("overhang") && themeRuntime.overhangHeight() > 0.0)
      m.overhangPad = std::ceil(themeRuntime.overhangHeight());

    m.totalW = int(std::round(m.pillWidth)) + int(kMargin) * 2;
    m.totalH = int(kPillHeight) + int(kMargin) * 2 + int(m.overhangPad);
    m.pillWidth = qreal(m.totalW - int(kMargin) * 2);
    return m;
  }

  void positionAndResize(const LayoutMetrics &m, qreal slideOffset) {
    const QSize sz(m.totalW, m.totalH);
    const bool isTop = position == "top";
    if (sz != lastSize) {
      resize(sz);
      lastSize = sz;
    }
#ifdef FINPUT_LAYER
    if (layer) {
      const int anchorTop = isTop ? 1 : 0;
      if (isVisible() && lastAnchorTop != -1 && lastAnchorTop != anchorTop)
        hide();
      lastAnchorTop = anchorTop;
      layer->setWantsToBeOnActiveScreen(true);
      layer->setDesiredSize(sz);
      if (isTop) {
        layer->setAnchors(LayerShellQt::Window::AnchorTop);
        const int topMargin = std::max(
            0, int(std::lround(Spec::kTopEdgeOffsetDip - kMargin - m.overhangPad + slideOffset)));
        layer->setMargins(QMargins(0, topMargin, 0, 0));
      } else {
        layer->setAnchors(LayerShellQt::Window::AnchorBottom);
        const int bottomMargin =
            std::max(0, int(std::lround(Spec::kBottomEdgeOffsetDip - kMargin - slideOffset)));
        layer->setMargins(QMargins(0, 0, 0, bottomMargin));
      }
      if (!isVisible())
        show();
      return;
    }
#endif
    QScreen *out = QGuiApplication::screenAt(QCursor::pos());
    if (!out)
      out = QGuiApplication::primaryScreen();
    if (out) {
      const QRect work = out->availableGeometry();
      const int winX = work.left() + (work.width() - m.totalW) / 2;
      const int baseY =
          isTop ? work.top() + int(std::lround(Spec::kTopEdgeOffsetDip - kMargin - m.overhangPad))
                : work.bottom() - m.totalH - int(std::lround(Spec::kBottomEdgeOffsetDip - kMargin));
      const int winY = baseY + int(std::lround(slideOffset));
      setPosition(winX, winY);
    }
    if (!isVisible())
      show();
  }

  void tick() {
    if (renderState == VoiceOverlayState::Hidden) {
      animTimer.stop();
      return;
    }
    const qint64 now = clock.elapsed();
    qreal slideOffset = 0.0;
    if (fadingOut) {
      const qreal t = qreal(now - fadeStartMs) / qreal(Spec::kFadeOutMs);
      if (t >= 1.0) {
        hideImmediate();
        return;
      }
      slideOffset = (position == "top" ? -6.0 : 6.0) * t;
    } else {
      const qreal t = qreal(now - stateStartMs) / qreal(Spec::kFadeInMs);
      const qreal eased = easeOutCubic(t);
      slideOffset = (position == "top" ? -8.0 : 8.0) * (1.0 - eased);
    }

    for (size_t i = 0; i < kSpectrumBands; ++i) {
      const float diff = targetLevels[i] - displayLevels[i];
      displayLevels[i] += diff * (diff > 0.0f ? 0.60f : 0.26f);
    }
    displayRms += (targetRms - displayRms) * (targetRms > displayRms ? 0.55f : 0.28f);

    if (now - lastAppearanceCheck >= 500) {
      lastAppearanceCheck = now;
      syncAppearance(false);
    }
    const auto m = computeLayout(now);
    if (shell) {
      if (shell->uploading())
        return;
      const QSize canvas(m.totalW, m.totalH);
      QImage image(canvas * shell->outputScale, QImage::Format_RGBA8888_Premultiplied);
      if (image.isNull())
        return;
      image.setDevicePixelRatio(shell->outputScale);
      {
        QPainter painter(&image);
        paintFrame(painter, canvas, now);
      }
      const bool top = position == "top";
      const int margin = qRound(top ? Spec::kTopEdgeOffsetDip - kMargin - m.overhangPad + slideOffset
                                    : Spec::kBottomEdgeOffsetDip - kMargin - slideOffset);
      shell->presentVoice(top, margin, m.isRec && !fadingOut, image);
      return;
    }
    positionAndResize(m, slideOffset);
    update();
  }

  void paintFrame(QPainter &p, const QSize &canvasSize, qint64 now) {
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(QRect(QPoint(), canvasSize), Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    if (renderState == VoiceOverlayState::Hidden)
      return;

    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    qreal alpha = 1.0;
    if (fadingOut) {
      const qreal t = qreal(now - fadeStartMs) / qreal(Spec::kFadeOutMs);
      alpha = std::clamp(1.0 - easeOutCubic(t), 0.0, 1.0);
    } else {
      const qreal t = qreal(now - stateStartMs) / qreal(Spec::kFadeInMs);
      alpha = easeOutCubic(t);
    }

    const auto m = computeLayout(now);
    const qreal pillTop = kMargin + m.overhangPad;
    const QRectF pillRect(kMargin, pillTop, m.pillWidth, kPillHeight);
    const qreal pillRadius = kPillHeight * 0.5;
    const qreal cy = pillRect.center().y();

    const QColor themeMark = pal.mark;
    const QColor themeAccent = pal.accent;
    const QColor readyGreen = dark ? QColor::fromRgbF(0.133, 0.773, 0.369)
                                   : QColor::fromRgbF(0.086, 0.639, 0.290);
    const QColor warmNotice = dark ? QColor::fromRgbF(0.961, 0.620, 0.043)
                                   : QColor::fromRgbF(0.851, 0.467, 0.024);

    const bool inReadyBurst = m.isRec && readyBurstMs > 0 && now >= readyBurstMs &&
                              static_cast<uint64_t>(now - readyBurstMs) < Spec::kReadyBurstMs;
    const qreal readyBurstT =
        inReadyBurst ? qreal(now - readyBurstMs) / qreal(Spec::kReadyBurstMs) : 1.0;
    const double timeSec = double(now % 600000LL) * 0.001;

    // 1. Ambient outer glow rings strictly following Finput's active color theme
    {
      const qreal glowBoost =
          m.isRec ? (0.42 + 0.50 * displayRms + (inReadyBurst ? 0.25 * (1.0 - readyBurstT) : 0.0))
                  : 0.32;
      const QColor glowTint =
          (renderState == VoiceOverlayState::Notice || renderState == VoiceOverlayState::Loading)
              ? warmNotice
              : (inReadyBurst ? lerpColor(themeAccent, readyGreen, 1.0 - readyBurstT) : themeAccent);
      p.setPen(Qt::NoPen);
      for (int ring = 3; ring >= 1; --ring) {
        const qreal expand = qreal(ring) * 3.2;
        const qreal r = pillRadius + expand;
        const qreal ringAlpha = alpha * glowBoost * (0.14 / qreal(ring));
        p.setBrush(withAlpha(glowTint, ringAlpha));
        p.drawRoundedRect(pillRect.adjusted(-expand, -expand, expand, expand), r, r);
      }
    }

    // 2. Capsule background (Theme Surface shader or themed card fill)
    const bool hasSurface = themeRuntime.hasSurfaceShader();
    bool surfaceDrawn = false;
    if (hasSurface) {
      p.save();
      p.setOpacity(alpha * (dark ? 0.96 : 0.98));
      surfaceDrawn = themeRuntime.renderSurface(p, pillRect, pillRadius, dark, timeSec);
      p.restore();
    }
    if (!surfaceDrawn) {
      p.setPen(Qt::NoPen);
      p.setBrush(withAlpha(pal.card, alpha * (dark ? 0.94 : 0.96)));
      p.drawRoundedRect(pillRect, pillRadius, pillRadius);
    }

    // 3. Theme Lua foreground layer (clipped to pill capsule)
    if (themeRuntime.hasLuaOverlay("foreground")) {
      p.save();
      p.setOpacity(alpha);
      themeRuntime.renderOverlay(p, pillRect, QRectF(0, 0, pillRect.width(), pillRect.height()),
                                 pillRadius, "foreground", dark, japaneseUi, timeSec, true,
                                 displayRms);
      p.restore();
    }

    // 4. Animated flowing gradient border around the capsule
    {
      const double orbit = timeSec * (m.isRec ? 2.2 : 1.4);
      const qreal cx = pillRect.center().x();
      const qreal dx = std::cos(orbit) * (m.pillWidth * 0.5);
      const qreal dy = std::sin(orbit) * (kPillHeight * 0.5);

      QColor edgeA =
          renderState == VoiceOverlayState::Notice
              ? warmNotice
              : lerpColor(pal.line, themeMark, m.isRec ? 0.75 : 0.45);
      QColor edgeB =
          renderState == VoiceOverlayState::Notice
              ? pal.line
              : lerpColor(themeAccent, Qt::white, dark ? 0.25 : 0.08);
      edgeA.setAlphaF(std::clamp(
          alpha * (surfaceDrawn ? (dark ? 0.55 : 0.48)
                                : (m.isRec ? (0.65 + 0.35 * displayRms) : 0.65)),
          0.0, 1.0));
      edgeB.setAlphaF(std::clamp(alpha * (surfaceDrawn ? (dark ? 0.72 : 0.62) : 0.92), 0.0, 1.0));

      QLinearGradient grad(QPointF(cx - dx, cy - dy), QPointF(cx + dx, cy + dy));
      grad.setColorAt(0.0, edgeA);
      grad.setColorAt(0.5, edgeB);
      grad.setColorAt(1.0, edgeA);
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(QBrush(grad), 1.65));
      p.drawRoundedRect(pillRect, pillRadius, pillRadius);
    }

    // 5. Theme Lua overhang and ambient layers
    if (themeRuntime.hasLuaOverlay("overhang") && m.overhangPad > 0.0) {
      QRectF ohRect(kMargin, pillTop - m.overhangPad, m.pillWidth, m.overhangPad);
      p.save();
      p.setOpacity(alpha);
      themeRuntime.renderOverlay(p, ohRect, QRectF(0, 0, ohRect.width(), ohRect.height()),
                                 pillRadius, "overhang", dark, japaneseUi, timeSec, false,
                                 displayRms);
      p.restore();
    }
    if (themeRuntime.hasLuaOverlay("ambient")) {
      QRectF fullRect(0, 0, canvasSize.width(), canvasSize.height());
      p.save();
      p.setOpacity(alpha);
      themeRuntime.renderOverlay(p, fullRect, pillRect, pillRadius, "ambient", dark, japaneseUi,
                                 timeSec, false, displayRms);
      p.restore();
    }

    // 6. Left status cue
    const qreal iconCx = kMargin + 23.0;
    const qreal iconCy = cy;
    if (m.isRec) {
      if (inReadyBurst) {
        const qreal burstR = 5.0 + 13.0 * easeOutCubic(readyBurstT);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(withAlpha(readyGreen, alpha * (1.0 - readyBurstT) * 0.85), 1.8));
        p.drawEllipse(QPointF(iconCx, iconCy), burstR, burstR);
      }
      const qreal pulse = 0.5 + 0.5 * std::sin(timeSec * 5.2);
      const qreal outerR = 7.2 + 2.8 * pulse + 3.5 * displayRms;
      p.setPen(Qt::NoPen);
      p.setBrush(withAlpha(readyGreen, alpha * (0.28 + 0.25 * displayRms)));
      p.drawEllipse(QPointF(iconCx, iconCy), outerR, outerR);

      p.setBrush(withAlpha(readyGreen, alpha));
      p.drawEllipse(QPointF(iconCx, iconCy), 4.8, 4.8);
      if (renderState == VoiceOverlayState::RecordingToggle) {
        p.setBrush(withAlpha(Qt::white, alpha * 0.92));
        p.drawEllipse(QPointF(iconCx, iconCy), 1.8, 1.8);
      }
    } else if (renderState == VoiceOverlayState::Loading ||
               renderState == VoiceOverlayState::Transcribing) {
      const qreal r = renderState == VoiceOverlayState::Loading ? 7.2 : 6.2;
      const double startAngle = timeSec * 5.5;
      for (int s = 0; s < 10; ++s) {
        const double a0 = startAngle + double(s) * 0.35;
        const double a1 = a0 + 0.35;
        QPen segPen(withAlpha(themeAccent, alpha * (0.2 + 0.8 * (double(s) / 9.0))), 1.9,
                    Qt::SolidLine, Qt::RoundCap);
        p.setPen(segPen);
        p.drawLine(QPointF(iconCx + std::cos(a0) * r, iconCy + std::sin(a0) * r),
                   QPointF(iconCx + std::cos(a1) * r, iconCy + std::sin(a1) * r));
      }
      if (renderState == VoiceOverlayState::Loading) {
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(warmNotice, alpha));
        p.drawEllipse(QPointF(iconCx, iconCy), 3.4, 3.4);
      }
    } else if (renderState == VoiceOverlayState::Preview) {
      p.setPen(QPen(withAlpha(readyGreen, alpha), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p.drawLine(QPointF(iconCx - 4.5, iconCy + 0.5), QPointF(iconCx - 1.2, iconCy + 4.0));
      p.drawLine(QPointF(iconCx - 1.2, iconCy + 4.0), QPointF(iconCx + 5.0, iconCy - 3.5));
    } else {
      p.setPen(Qt::NoPen);
      p.setBrush(withAlpha(warmNotice, alpha));
      p.drawEllipse(QPointF(iconCx, iconCy), 4.5, 4.5);
    }

    // 7. Right language/timer chip (hidden in Preview/Notice)
    qreal contentRight = kMargin + m.pillWidth - 16.0;
    if (m.isRec || renderState == VoiceOverlayState::Loading ||
        renderState == VoiceOverlayState::Transcribing) {
      const qreal chipH = 22.0;
      const qreal chipX = kMargin + m.pillWidth - 12.0 - m.badgeW;
      const qreal chipY = cy - chipH * 0.5;
      const QRectF chipRect(chipX, chipY, m.badgeW, chipH);
      p.setPen(Qt::NoPen);
      p.setBrush(withAlpha(pal.tint, alpha * (surfaceDrawn ? 0.72 : (dark ? 0.85 : 0.95))));
      p.drawRoundedRect(chipRect, chipH * 0.5, chipH * 0.5);

      p.setFont(badgeFont());
      p.setPen(withAlpha(pal.soft, alpha));
      p.drawText(chipRect, Qt::AlignCenter, m.rightText);
      contentRight = chipX - 10.0;
    }

    // 8. Center content: 16-bar live spectrum or status/draft/preview text
    const qreal contentLeft = kMargin + 40.0;
    if (m.isRec && m.label.isEmpty()) {
      const qreal availW = std::max<qreal>(60.0, contentRight - contentLeft);
      const qreal barPitch = availW / qreal(kSpectrumBands);
      const qreal barW = std::clamp<qreal>(barPitch * 0.52, 2.2, 4.2);
      const qreal maxBarH = Spec::kMaxBarHDip;
      const qreal minBarH = Spec::kMinBarHDip;
      p.setPen(Qt::NoPen);
      for (size_t i = 0; i < kSpectrumBands; ++i) {
        const qreal wave = 0.03 + 0.025 * std::sin(timeSec * 4.5 + double(i) * 0.55);
        const qreal energy = std::clamp<qreal>(std::max<qreal>(wave, displayLevels[i]), 0.0, 1.0);
        const qreal barH = minBarH + (maxBarH - minBarH) * energy;
        const qreal bx = contentLeft + (qreal(i) + 0.5) * barPitch - barW * 0.5;
        const qreal by = cy - barH * 0.5;
        QColor barColor = lerpColor(themeMark, themeAccent, 0.25 + 0.75 * energy);
        barColor.setAlphaF(std::clamp(alpha * (0.68 + 0.32 * energy), 0.0, 1.0));
        p.setBrush(barColor);
        p.drawRoundedRect(QRectF(bx, by, barW, barH), barW * 0.5, barW * 0.5);
      }
    } else if (!m.label.isEmpty()) {
      QRectF textRect(contentLeft, pillTop, std::max<qreal>(20.0, contentRight - contentLeft),
                      kPillHeight);
      p.setFont(mainFont());
      p.setPen(withAlpha(pal.ink, alpha));
      QFontMetricsF fm(mainFont());
      const QString elided = fm.elidedText(m.label, Qt::ElideRight, textRect.width());
      p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided);
    }
  }

  static VoiceOverlayState parseState(const QString &name) {
    if (name == "loading") return VoiceOverlayState::Loading;
    if (name == "recording_hold") return VoiceOverlayState::RecordingHold;
    if (name == "recording_toggle") return VoiceOverlayState::RecordingToggle;
    if (name == "transcribing") return VoiceOverlayState::Transcribing;
    if (name == "preview") return VoiceOverlayState::Preview;
    if (name == "notice") return VoiceOverlayState::Notice;
    return VoiceOverlayState::Hidden;
  }

  void handleJsonLine(const QByteArray &line) {
    auto doc = QJsonDocument::fromJson(line);
    if (!doc.isObject())
      return;
    const auto obj = doc.object();
    const QString cmd = obj.value("cmd").toString();
    if (cmd == "config") {
      syncAppearance(true);
      if (obj.contains("position"))
        position = obj.value("position").toString() == "top" ? "top" : "bottom";
      if (obj.contains("lang"))
        languageCode = obj.value("lang").toString();
      if (obj.contains("ja_ui"))
        japaneseUi = obj.value("ja_ui").toBool();
      updateLanguageBadge();
      if (renderState != VoiceOverlayState::Hidden)
        tick();
      return;
    }
    if (cmd == "levels") {
      std::array<float, kSpectrumBands> lv{};
      const auto arr = obj.value("bands").toArray();
      for (size_t i = 0; i < kSpectrumBands && int(i) < arr.size(); ++i)
        lv[i] = std::clamp(float(arr[int(i)].toDouble()), 0.0f, 1.0f);
      setLevels(lv, float(obj.value("rms").toDouble()));
      return;
    }
    if (cmd == "hide") {
      hideSmooth();
      return;
    }
    if (cmd == "hide_immediate") {
      hideImmediate();
      return;
    }
    if (cmd == "state") {
      syncAppearance(false);
      if (obj.contains("position"))
        position = obj.value("position").toString() == "top" ? "top" : "bottom";
      if (obj.contains("lang"))
        languageCode = obj.value("lang").toString();
      if (obj.contains("ja_ui"))
        japaneseUi = obj.value("ja_ui").toBool();
      updateLanguageBadge();
      const auto next = parseState(obj.value("state").toString());
      const QString text = obj.value("text").toString();
      const int dur = obj.value("duration_ms").toInt(0);
      if (next == VoiceOverlayState::Preview)
        showPreview(text, dur > 0 ? dur : 950);
      else if (next == VoiceOverlayState::Notice)
        showNotice(text, dur > 0 ? dur : 2400);
      else
        setState(next, text);
    }
  }

  void receiveSocket() {
    char buf[8192];
    const ssize_t n = ::read(int(socket->socket()), buf, sizeof buf);
    if (n <= 0) {
      if (n < 0 && (errno == EINTR || errno == EAGAIN))
        return;
      QCoreApplication::quit();
      return;
    }
    readBuf.append(buf, int(n));
    int nl = -1;
    while ((nl = readBuf.indexOf('\n')) >= 0) {
      QByteArray line = readBuf.left(nl).trimmed();
      readBuf.remove(0, nl + 1);
      if (!line.isEmpty())
        handleJsonLine(line);
    }
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    paintFrame(p, size(), clock.elapsed());
  }

public:
  explicit VoiceOverlayWindow(int fd = -1, ShellPanel *panel = nullptr) : shell(panel) {
    if (shell) {
      connect(shell, &ShellPanel::output, this, [this](uint, int scale) {
        shell->outputScale = std::clamp(scale, 1, 4);
      });
      connect(shell, &ShellPanel::colorScheme, this, [this](bool value) {
        shell->dark = value;
        syncAppearance(true);
      });
    }
    auto flags = Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::Tool |
                 Qt::WindowTransparentForInput;
    if (QGuiApplication::platformName() == "xcb")
      flags |= Qt::BypassWindowManagerHint;
    setFlags(flags);
    auto fmt = format();
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

#ifdef FINPUT_LAYER
    if (!gnomeWayland() && QGuiApplication::platformName().startsWith("wayland")) {
      layer = LayerShellQt::Window::get(this);
      layer->setScope("finput-voice-overlay");
      layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
      layer->setActivateOnShow(false);
      layer->setExclusiveZone(-1);
      layer->setLayer(LayerShellQt::Window::LayerOverlay);
    }
#endif

    if (auto *desktop = GnomeAppearance::get())
      connect(desktop, &GnomeAppearance::changed, this, [this] { syncAppearance(true); });
    clock.start();
    syncAppearance(true);

    animTimer.setTimerType(Qt::PreciseTimer);
    animTimer.setInterval(shell ? 33 : kAnimIntervalMs);
    connect(&animTimer, &QTimer::timeout, this, [this] { tick(); });

    autoHideTimer.setSingleShot(true);
    connect(&autoHideTimer, &QTimer::timeout, this, [this] { hideSmooth(); });

    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
      syncAppearance(true);
      if (renderState != VoiceOverlayState::Hidden)
        update();
    });

    if (fd >= 0) {
      socket = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
      connect(socket.get(), &QSocketNotifier::activated, this, [this] { receiveSocket(); });
    }
  }

  void setState(VoiceOverlayState next, const QString &text = {}) {
    if (next == VoiceOverlayState::Hidden) {
      hideSmooth();
      return;
    }
    autoHideTimer.stop();
    const qint64 now = clock.elapsed();
    if (renderState == VoiceOverlayState::Hidden || fadingOut) {
      stateStartMs = now;
      displayLevels.fill(0.0f);
      displayRms = 0.0f;
    }
    if ((next == VoiceOverlayState::RecordingHold || next == VoiceOverlayState::RecordingToggle) &&
        state != VoiceOverlayState::RecordingHold && state != VoiceOverlayState::RecordingToggle) {
      recordStartMs = now;
      readyBurstMs = now;
    }
    state = next;
    renderState = next;
    messageText = text;
    fadingOut = false;
    if (!animTimer.isActive())
      animTimer.start();
    tick();
  }

  void showPreview(const QString &text, int durationMs = Spec::kDefaultPreviewMs) {
    setState(VoiceOverlayState::Preview, text);
    autoHideTimer.start(durationMs);
  }

  void showNotice(const QString &text, int durationMs = Spec::kDefaultNoticeMs) {
    setState(VoiceOverlayState::Notice, text);
    autoHideTimer.start(durationMs);
  }

  void setLevels(const std::array<float, kSpectrumBands> &levels, float rms) {
    targetLevels = levels;
    targetRms = std::clamp(rms, 0.0f, 1.0f);
  }

  void hideSmooth() {
    if (renderState == VoiceOverlayState::Hidden)
      return;
    autoHideTimer.stop();
    if (!fadingOut) {
      fadingOut = true;
      fadeStartMs = clock.elapsed();
      state = VoiceOverlayState::Hidden;
      if (!animTimer.isActive())
        animTimer.start();
    }
  }

  void hideImmediate() {
    if (shell)
      shell->clear();
    autoHideTimer.stop();
    animTimer.stop();
    fadingOut = false;
    state = VoiceOverlayState::Hidden;
    renderState = VoiceOverlayState::Hidden;
    hide();
  }

  VoiceOverlayState currentRenderState() const { return renderState; }

  QImage renderSnapshot(qint64 elapsedMs = 200) {
    const auto m = computeLayout(stateStartMs + elapsedMs);
    QImage img(m.totalW, m.totalH, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    paintFrame(p, img.size(), stateStartMs + elapsedMs);
    return img;
  }
};

} // namespace finput
