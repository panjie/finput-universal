#pragma once
#include "CandidateCard.hpp"
#include "paint.hpp"
#include "desktop.hpp"
#include "ShellPanel.hpp"
#include <QDBusConnection>
#include <QDBusPendingReply>
#include "settings.hpp"
#include <QApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QProcess>
#include <QRasterWindow>
#include <QScreen>
#include <QSocketNotifier>
#include <QStyleHints>
#include <QTimer>
#include <sys/mman.h>
#ifdef FINPUT_LAYER
#include <LayerShellQt/Window>
#endif

namespace finput {
// Convert only the surface-local offset. Screen origins are already logical.
inline QRect logicalCaret(const Anchor &a, QPoint origin) {
  const double scale = a.scale > 0 ? a.scale : 1;
  return {origin + QPoint(qRound(a.x / scale), qRound(a.y / scale)),
          QSize(1, std::max(1, qRound(a.height / scale)))};
}

inline double screenDistance(QRect bounds, QPoint point) {
  double dx = double(point.x()) - std::clamp(point.x(), bounds.left(), bounds.right());
  double dy = double(point.y()) - std::clamp(point.y(), bounds.top(), bounds.bottom());
  return dx * dx + dy * dy;
}

class Popup final : public QRasterWindow {
  std::unique_ptr<ShellPanel> shell;
  Anchor anchor{};
  Result current{};
  int hoverId = -1;
  Settings settings;
  uint64_t stamp = 0;
  uint64_t themesStamp = 0;
  ui::Palette pal;
  QString scheme;
  ui::SeasonalEffect effect = ui::SeasonalEffect::None;
  ui::ThemeRuntime themeRuntime;
  QMargins cardOuter;
  std::optional<ui::CandidateCard> card;
  QSocketNotifier socket;
  QTimer timer;
  QTimer animTimer;
  QTimer iconTimer;
  QElapsedTimer iconClock;
  QIcon modeIcon;
  static constexpr int iconSize = 16, gap = 6, visibleMs = 1000, fadeMs = 160;
  bool showingIcon() const { return anchor.icon != ModeIcon::None; }
  void drawIcon(QPainter &p, int offset) {
    p.setOpacity(std::clamp(
        (visibleMs + fadeMs - iconClock.elapsed()) / double(fadeMs), 0.0, 1.0));
    modeIcon.paint(&p, QRect(offset, offset, iconSize, iconSize));
  }
  QElapsedTimer animClock;
  QProcess windowInfo;
  const bool gnome = gnomeWayland();
  bool pendingOrigin = false;
  std::optional<QPoint> origin;
  unsigned generation = 0, queried = 0;
  bool locating = false;

  bool hasContent(const Result &r) const {
    return showingIcon() || !r.candidates.empty() || r.rawPlaceholder ||
           (r.segmented && !r.preedit.empty());
  }
  static Action toAction(ui::CardHitKind kind) {
    switch (kind) {
    case ui::CardHitKind::Candidate:
      return Action::Select;
    case ui::CardHitKind::SegmentHit:
      return Action::SegmentHit;
    case ui::CardHitKind::MoveCaret:
      return Action::MoveCaret;
    case ui::CardHitKind::None:
      break;
    }
    return Action::Ready;
  }
  void locate() {
    if (shell || anchor.placement != Placement::Relative || !hasContent(current) ||
        (!gnome && !qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE")) ||
        pendingOrigin ||
        windowInfo.state() != QProcess::NotRunning)
      return;
    queried = generation;
    if (!origin && !isVisible()) {
      locating = true;
      QTimer::singleShot(70, this, [this, expected = generation] {
        if (generation == expected && locating) {
          locating = false;
          refresh();
        }
      });
    }
    if (!gnome) {
      windowInfo.start("hyprctl", {"-j", "activewindow"});
      return;
    }
    auto call = QDBusMessage::createMethodCall(
        "org.gnome.Shell", "/org/finput/Position", "org.finput.Position", "GetOrigin");
    call.setAutoStartService(false);
    pendingOrigin = true;
    auto *watch = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(call, 150), this);
    connect(watch, &QDBusPendingCallWatcher::finished, this, [this, watch] {
      QDBusPendingReply<bool, int, int> result = *watch;
      watch->deleteLater();
      pendingOrigin = false;
      if (queried != generation) {
        locate();
        return;
      }
      locating = false;
      if (!hasContent(current) || anchor.placement != Placement::Relative)
        return;
      std::optional<QPoint> point;
      if (result.isValid() && result.argumentAt<0>())
        point = QPoint(result.argumentAt<1>(), result.argumentAt<2>());
      if (origin != point || !isVisible()) {
        origin = point;
        refresh();
      }
    });
  }
#ifdef FINPUT_LAYER
  LayerShellQt::Window *layer = nullptr;
#endif
  void reply(Action action, int index = 0) {
    Feedback f{anchor.serial, action, index};
    if (transfer(socket.socket(), &f, sizeof f, true, MSG_DONTWAIT) != sizeof f)
      QCoreApplication::quit();
  }
  void drawFrame(QImage &image, int scale = pixelScale) {
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    if (showingIcon())
      drawIcon(painter, gap);
    else
      card->paint(painter, pal, hoverId, effect, animClock.elapsed() * 0.001,
                  &themeRuntime, cardOuter);
  }
  bool paintNative() {
    auto size = card ? card->totalSize(cardOuter)
                     : QSize(iconSize + gap, iconSize + gap);
    if (shell) {
      int scale = shell->outputScale;
      // Keep very wide grids within the Shell transport budget.
      while (scale > 1 && (qint64(size.width()) * size.height() * scale * scale >
                           4 * 1024 * 1024 || size.width() * scale > 8192))
        --scale;
      QImage image(size * scale, QImage::Format_RGBA8888_Premultiplied);
      if (image.isNull())
        return false;
      drawFrame(image, scale);
      return shell->present(anchor, image);
    }
    auto regions =
        card ? card->nativeTargets(maxPaintTargets) : QList<ui::CardRegion>{};
    Paint msg{{anchor.serial, Action::Paint, 0},
              size.width(),
              size.height(),
              int(regions.size()),
              {}};
    for (int i = 0; i < msg.count; ++i) {
      const auto &r = regions[i];
      msg.targets[i] = {r.rect.x() + cardOuter.left(),
                        r.rect.y() + cardOuter.top(), r.rect.width(),
                        r.rect.height(), toAction(r.kind), r.index};
    }
    int fd = memfd_create("finput-card", MFD_CLOEXEC);
    if (fd < 0)
      return false;
    size *= pixelScale;
    auto bytes = size.width() * size.height() * 4;
    void *data = MAP_FAILED;
    if (!ftruncate(fd, bytes))
      data = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    bool ok = false;
    if (data != MAP_FAILED) {
      {
        QImage image(static_cast<uchar *>(data), size.width(), size.height(),
                     QImage::Format_ARGB32_Premultiplied);
        drawFrame(image);
      }
      munmap(data, bytes);
      ok = paintMessage(socket.socket(), msg, fd, true) == sizeof msg;
    }
    ::close(fd);
    return ok;
  }
  void place(QSize size, QPoint pos, bool located, QScreen *output) {
    auto bounds = output->geometry();
    resize(size);
#ifdef FINPUT_LAYER
    if (layer) {
      // A mapped layer surface is bound to its output until it is remapped.
      if (isVisible() && (layer->wantsToBeOnActiveScreen() == located ||
                          (located && layer->screen() != output)))
        hide();
      if (located)
        layer->setScreen(output);
      layer->setWantsToBeOnActiveScreen(!located);
      layer->setDesiredSize(size);
      if (located) {
        layer->setAnchors(
            LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorLeft) |
            LayerShellQt::Window::AnchorTop);
        layer->setMargins(
            QMargins(pos.x() - bounds.left(), pos.y() - bounds.top(), 0, 0));
      } else {
        layer->setAnchors(LayerShellQt::Window::AnchorBottom);
        layer->setMargins(QMargins(0, 0, 0, 56));
      }
    } else
#endif
      setPosition(pos);
    show();
  }
  void refresh() {
    if (!hasContent(current) ||
        (locating && anchor.placement == Placement::Relative))
      return;
    QRect caret(anchor.x, anchor.y, 1, std::max(anchor.height, 1));
    bool located = anchor.placement == Placement::Global;
    if (anchor.placement == Placement::Relative && origin) {
      caret = logicalCaret(anchor, *origin);
      located = true;
    }
    auto *output =
        located ? QGuiApplication::screenAt(caret.topLeft()) : nullptr;
    if (!output) {
      output = screen();
      // Rounding at a fractional edge or unplugging an output can leave
      // the caret in a gap. Pick the closest output instead of the last one.
      if (located) {
        const auto point = caret.topLeft();
        for (auto *candidate : QGuiApplication::screens())
          if (screenDistance(candidate->geometry(), point) <
              screenDistance(output->geometry(), point))
            output = candidate;
      }
    }
    auto bounds = output->availableGeometry();

    if (showingIcon()) {
      if (!iconTimer.isActive()) {
        iconClock.start();
        iconTimer.start(visibleMs);
      }
      if (shell || anchor.placement == Placement::Native) {
        hide();
        if (!paintNative())
          QCoreApplication::quit();
        return;
      }
      int x = caret.right() + gap, y = caret.bottom() + gap;
      if (x + iconSize > bounds.right() + 1)
        x = caret.left() - gap - iconSize;
      if (y + iconSize > bounds.bottom() + 1)
        y = caret.top() - gap - iconSize;
      auto pos =
          located
              ? QPoint(
                    std::clamp(x, bounds.left(), bounds.right() - iconSize + 1),
                    std::clamp(y, bounds.top(), bounds.bottom() - iconSize + 1))
              : QPoint(bounds.center().x() - iconSize / 2,
                       bounds.bottom() - iconSize - 55);
      place(QSize(iconSize, iconSize), pos, located, output);
      update();
      return;
    }
    auto path = defaultSettingsPath();
    auto next = settingsFileStamp(path);
    if (next != stamp) {
      settings = next ? loadSettings(path) : Settings{};
      stamp = next;
    }
    bool dark = settings.theme == "Dark" ||
                (settings.theme == "System" &&
                 (shell ? shell->dark : ui::isSystemDark()));
    auto themesDir = userThemesDir(path);
    // During composition the refresh timer already checks asset changes.
    if (!timer.isActive())
      themesStamp = ui::themesDirStamp(themesDir);
    themeRuntime.sync(settings, themesDir, dark, themesStamp);
    scheme = ui::effectiveColorScheme(settings.colorScheme, settings.colorSeed);
    effect = themeRuntime.seasonalEffect();
    pal = themeRuntime.palette();
    ui::CardOptions opts;
    opts.reading = QString::fromStdString(current.preedit);
    for (const auto &w : current.candidates)
      opts.words.append(QString::fromStdString(w));
    for (uint8_t m : current.marks)
      opts.marks.append(m);
    opts.layout = QString::fromStdString(current.layout);
    opts.family = QString::fromStdString(settings.candidateFont);
    opts.points = settings.candidateFontSize;
    opts.horizontal = settings.horizontal;
    opts.perLine = settings.pageSize;
    opts.available = std::min(1200, bounds.width() - 16);
    opts.selected = current.selected;
    opts.grid = current.grid;
    opts.gridPages = current.gridPages;
    opts.pinyinCaret = current.pinyinCaret;
    opts.hint = current.hint;
    opts.japaneseUi = ui::isJapaneseUi(settings.uiLanguage);

    cardOuter = themeRuntime.outerMargins(pal.dark);
    card.emplace(opts);
    if (shell || anchor.placement == Placement::Native) {
      if (isVisible())
        hide();
      if (themeRuntime.wantsAnimation()) {
        int ms = std::max(50, themeRuntime.animationIntervalMs());
        if (!animTimer.isActive() || animTimer.interval() != ms)
          animTimer.start(ms);
      } else {
        animTimer.stop();
      }
      if (!paintNative())
        QCoreApplication::quit();
      return;
    }
    auto size = card->totalSize(cardOuter);
    auto pos =
        located ? ui::popupPosition(bounds.adjusted(6, 6, -6, -6), caret,
                                    card->size, cardOuter)
                : QPoint(bounds.center().x() - size.width() / 2,
                         bounds.bottom() - size.height() - 55);
    place(size, pos, located, output);
    if (themeRuntime.wantsAnimation()) {
      int ms = themeRuntime.animationIntervalMs();
      if (!animTimer.isActive() || animTimer.interval() != ms)
        animTimer.start(ms);
    } else {
      animTimer.stop();
    }
    update();
  }
  void receive() {
    char buf[packetLimit + sizeof(Anchor)];
    auto n = transfer(socket.socket(), buf, sizeof buf, false);
    if (n == sizeof(Feedback)) {
      Feedback gesture{};
      memcpy(&gesture, buf, sizeof gesture);
      if (gesture.action == Action::ThemeGesture && gesture.serial == anchor.serial &&
          anchor.placement == Placement::Native && card)
        applyGesture(true);
      return;
    }
    if (n < ssize_t(sizeof(Anchor)) || n > ssize_t(sizeof buf)) {
      QCoreApplication::quit();
      return;
    }
    const auto previous = anchor.serial;
    memcpy(&anchor, buf, sizeof anchor);
    if (previous != anchor.serial || !showingIcon())
      iconTimer.stop();
    auto r = decode({buf + sizeof anchor, size_t(n) - sizeof anchor});
    if (!r || !hasContent(*r)) {
      if (shell)
        shell->clear();
      anchor.icon = ModeIcon::None;
      hide();
      timer.stop();
      animTimer.stop();
      ++generation;
      locating = false;
      origin.reset();
      current = {};
      card.reset();
      return;
    }
    if (showingIcon()) {
      card.reset();
      timer.stop();
      animTimer.stop();
      if (!iconTimer.isActive())
        modeIcon =
            QIcon(anchor.icon == ModeIcon::Chinese    ? ":/modes/zh.ico"
                  : anchor.icon == ModeIcon::Japanese ? ":/modes/finput_ja.ico"
                                                      : ":/modes/en.ico");
    }
    setFlag(Qt::WindowTransparentForInput, showingIcon());
    current = std::move(*r);
    hoverId = -1;
    if (!origin)
      locate();
    refresh();
    if (!showingIcon() && !timer.isActive())
      timer.start(250);
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(QRect(QPoint(), size()), Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    if (showingIcon())
      drawIcon(p, 0);
    else if (card)
      card->paint(p, pal, hoverId, effect, animClock.elapsed() * 0.001,
                  &themeRuntime, cardOuter);
  }
  bool event(QEvent *e) override {
    if (e->type() == QEvent::Leave && hoverId != -1) {
      hoverId = -1;
      unsetCursor();
      update();
    }
    return QRasterWindow::event(e);
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    const QPoint local =
        e->position().toPoint() - QPoint(cardOuter.left(), cardOuter.top());
    const bool insideCard = card && QRect(QPoint(), card->size).contains(local);
    auto hit = insideCard ? card->hitTarget(local) : ui::CardHit{};
    if (hit.kind == ui::CardHitKind::MoveCaret)
      setCursor(Qt::IBeamCursor);
    else if (hit.kind != ui::CardHitKind::None)
      setCursor(Qt::PointingHandCursor);
    else
      unsetCursor();
    if (hoverId != hit.hoverId) {
      hoverId = hit.hoverId;
      update();
    }
  }
  void mousePressEvent(QMouseEvent *e) override {
    if (!card || e->button() != Qt::LeftButton)
      return;
    const QPoint local =
        e->position().toPoint() - QPoint(cardOuter.left(), cardOuter.top());
    if (!QRect(QPoint(), card->size).contains(local))
      return;
    auto hit = card->hitTarget(local);
    if (hit.kind != ui::CardHitKind::None)
      reply(toAction(hit.kind), hit.index);
  }
  void mouseDoubleClickEvent(QMouseEvent *e) override {
    if (!card)
      return;
    const QPoint local =
        e->position().toPoint() - QPoint(cardOuter.left(), cardOuter.top());
    if (!QRect(QPoint(), card->size).contains(local))
      return;
    bool right = e->button() == Qt::RightButton;
    if (!right && e->button() != Qt::LeftButton)
      return;
    if (!right && card->hitTarget(local).kind != ui::CardHitKind::None)
      return;
    applyGesture(right);
  }
  void applyGesture(bool right) {
    auto path = defaultSettingsPath();
    if (settingsFileStamp(path) != stamp)
      refresh();
    if (themeRuntime.handlesDoubleClick(right) &&
        themeRuntime.applyDoubleClick(right, settings)) {
      if (!saveSettings(path, settings)) {
        settings = loadSettings(path);
        refresh();
        return;
      }
      stamp = settingsFileStamp(path);
      refresh();
    }
  }
  void wheelEvent(QWheelEvent *e) override {
    if (card && e->angleDelta().y())
      reply(e->angleDelta().y() > 0 ? Action::Previous : Action::Next);
  }

public:
  explicit Popup(int fd) : socket(fd, QSocketNotifier::Read) {
    auto flags =
        Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::Tool;
    if (QGuiApplication::platformName() == "xcb")
      flags |= Qt::BypassWindowManagerHint;
    setFlags(flags);
    auto fmt = format();
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);
#ifdef FINPUT_LAYER
    if (QGuiApplication::platformName().startsWith("wayland")) {
      layer = LayerShellQt::Window::get(this);
      layer->setScope("finput-candidates");
      layer->setKeyboardInteractivity(
          LayerShellQt::Window::KeyboardInteractivityNone);
      layer->setActivateOnShow(false);
      layer->setExclusiveZone(-1);
      layer->setLayer(LayerShellQt::Window::LayerOverlay);
    }
#endif
    auto watch = [this](QScreen *output) {
      connect(output, &QScreen::geometryChanged, this, [this] { refresh(); });
      connect(output, &QScreen::availableGeometryChanged, this, [this] { refresh(); });
    };
    for (auto *output : QGuiApplication::screens())
      watch(output);
    connect(qApp, &QGuiApplication::screenAdded, this, [this, watch](QScreen *output) {
      watch(output);
      refresh();
    });
    connect(qApp, &QGuiApplication::screenRemoved, this,
            [this] { refresh(); }, Qt::QueuedConnection);
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged,
            this, [this] {
              if (card)
                refresh();
            });
    connect(&socket, &QSocketNotifier::activated, this, [this] { receive(); });
    iconTimer.setTimerType(Qt::PreciseTimer);
    connect(&iconTimer, &QTimer::timeout, this, [this] {
      if (iconClock.elapsed() >= visibleMs + fadeMs) {
        iconTimer.stop();
        if (shell)
          shell->clear();
        hide();
        anchor.icon = ModeIcon::None;
        reply(Action::DismissIcon);
        return;
      }
      if (iconTimer.interval() != 16)
        iconTimer.start(16);
      if (shell || anchor.placement == Placement::Native) {
        if (!paintNative())
          QCoreApplication::quit();
      } else
        update();
    });
    animClock.start();
    connect(&animTimer, &QTimer::timeout, this, [this] {
      if (!card || !hasContent(current) || !themeRuntime.wantsAnimation()) {
        animTimer.stop();
        return;
      }
      if (shell || anchor.placement == Placement::Native) {
        if (!paintNative())
          QCoreApplication::quit();
      } else if (isVisible()) {
        update();
      }
    });
    connect(&timer, &QTimer::timeout, this, [this] {
      locate();
      auto path = defaultSettingsPath();
      auto previousStamp = std::exchange(themesStamp, ui::themesDirStamp(userThemesDir(path)));
      if (stamp != settingsFileStamp(path) || previousStamp != themesStamp ||
          ui::effectiveColorScheme(settings.colorScheme, settings.colorSeed) !=
              scheme ||
          (!themeRuntime.effectPlugin() &&
           ui::resolveSeasonalEffect(settings.effectId, settings.effectSeed) != effect))
        refresh();
    });
    connect(&windowInfo, &QProcess::finished, this, [this] {
      auto at = QJsonDocument::fromJson(windowInfo.readAllStandardOutput())
                    .object()["at"]
                    .toArray();
      if (queried != generation) {
        locate();
        return;
      }
      bool first = locating;
      locating = false;
      if (hasContent(current) && anchor.placement == Placement::Relative) {
        if (at.size() == 2) {
          QPoint point(at[0].toInt(), at[1].toInt());
          if (point == origin)
            return;
          origin = point;
        } else if (!first)
          return;
        refresh();
      }
    });
    if (gnomeShellPanel()) {
      shell = std::make_unique<ShellPanel>();
      connect(shell.get(), &ShellPanel::output, this, [this](uint serial, int scale) {
        if (serial != uint(anchor.serial) || scale < 1 || scale > 4 ||
            shell->outputScale == scale || !hasContent(current))
          return;
        shell->outputScale = scale;
        if (!paintNative())
          QCoreApplication::quit();
      });
      connect(shell.get(), &ShellPanel::colorScheme, this, [this](bool dark) {
        shell->dark = dark;
        if (card && settings.theme == "System")
          refresh();
      });
      connect(shell.get(), &ShellPanel::pointer, this,
              [this](uint serial, int button, int x, int y) {
        if (!card || serial != uint(anchor.serial))
          return;
        const QPoint local(x - cardOuter.left(), y - cardOuter.top());
        auto hit = QRect(QPoint(), card->size).contains(local)
                       ? card->hitTarget(local)
                       : ui::CardHit{};
        if (button == 0) {
          if (hoverId != hit.hoverId) {
            hoverId = hit.hoverId;
            if (!paintNative())
              QCoreApplication::quit();
          }
        } else if (button == 1 && hit.kind != ui::CardHitKind::None)
          reply(toAction(hit.kind), hit.index);
        else if (button == 4 || button == 5)
          reply(button == 4 ? Action::Previous : Action::Next);
        else if (button == 3 || (button == 2 && hit.kind == ui::CardHitKind::None))
          applyGesture(button == 3);
      });
      if (!shell->start()) {
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
        return;
      }
    }
    reply(Action::Ready);
  }
};
} // namespace finput
